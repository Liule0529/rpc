#ifndef CONSISTENT_HASH_H
#define CONSISTENT_HASH_H

#include <vector>
#include <string>
#include <unordered_map>
#include <algorithm>
#include <shared_mutex>
#include <atomic> // C++11 支持原子操作
#include <thread> // C++11 支持线程
#include <functional>
#include <cmath>
#include <mutex>
#include <memory>

// ============================================================================
// ConsistentHash — 一致性哈希（带虚拟节点和自适应负载均衡）
// ============================================================================
//
// 【为什么需要一致性哈希？】
//   RPC 框架中，同一个服务可能部署在多台机器上（如 3 台 UserService）。
//   客户端需要选择一台机器来发送请求。最简单的做法是随机选或轮询，
//   但有一个致命问题：
//
//   普通哈希（如 hash(key) % N）的问题：
//     - 3 台机器，hash("Alice") % 3 = 1 → 选机器1
//     - 某天机器2 挂了，N 变成 2
//     - hash("Alice") % 2 = ?  → 可能选到机器0 了！
//     - 所有请求的映射都可能改变，缓存全部失效（缓存雪崩）
//
//   一致性哈希的解决方案：
//     - 把机器节点和请求 key 都映射到一个"哈希环"上（0 ~ 2^32-1）
//     - 请求顺时针找到第一个机器节点
//     - 增减机器只影响环上相邻的一小段数据，大部分映射不变
//
// 【虚拟节点是什么？】
//   真实节点 A → 创建 10 个虚拟节点 A#0, A#1, ..., A#9
//   每个虚拟节点在哈希环上占据不同位置
//   好处：
//     1. 数据分布更均匀（一个真实节点对应环上 10 个位置，而不是 1 个）
//     2. 增减节点时负载变化更平滑
//
// 【自适应 Rebalance 是什么？】
//   即使用了虚拟节点，某些节点仍可能分配到更多请求（哈希不均匀）。
//   本实现有一个后台线程每 2 秒检查负载分布：
//     - 如果某节点的请求量远超平均值（超过 balance_threshold 阈值）
//     - 自动调整该节点的虚拟节点数：负载高的少放虚拟节点，负载低的多放
//     - 这是比标准一致性哈希更高级的特性
//
// 【读写锁 shared_timed_mutex】
//   读操作（GetTargetNode）：用 shared_lock，允许多线程并发读
//   写操作（AddNodes/RemoveNode/UpdateNodes）：用 unique_lock，独占写
//   这是高性能的关键：100 个线程同时查哈希环不会互相阻塞
//

// 哈希配置参数
struct HashConfig
{
    int replicas;             // 初始每个节点的虚拟节点数（默认 10）
    int min_replicas;         // 最小虚拟节点数限制（默认 5，防止节点被"饿死"）
    int max_replicas;         // 最大虚拟节点数限制（默认 200，防止某个节点霸占太多环空间）
    double balance_threshold; // 负载不均阈值（例如 0.25 = 偏差超过 25% 才触发 rebalance）
};

class ConsistentHash
{
public:
    // 构造函数：传入配置（有默认值），启动后台 rebalance 线程
    ConsistentHash(HashConfig cfg = {10, 5, 200, 0.25});

    // 析构函数：停止后台线程
    ~ConsistentHash();

    // 批量添加节点（重建哈希环）
    void AddNodes(const std::vector<std::string> &nodes);

    // 移除单个节点
    void RemoveNode(const std::string &node);

    // 【核心方法】根据请求 key 选择一个目标节点
    // key: 请求标识（本项目用递增的 req_id 作为 key）
    // 返回: 目标节点的地址（如 "127.0.0.1:8000"）
    std::string GetTargetNode(const std::string &key);

    // 全量更新节点列表（ZK 检测到节点变化时调用）
    void UpdateNodes(const std::vector<std::string> &nodes);

    // 获取各节点的负载统计（用于调试和监控）
    std::unordered_map<std::string, double> GetStats();

private:
    // CRC32 哈希函数：把字符串映射到 uint32_t（0 ~ 2^32-1）
    uint32_t hash_func(const std::string &data);

    // 内部方法：添加一个节点及其虚拟节点到哈希环
    void add_node_internal(const std::string &node, int replicas);

    // 启动后台负载均衡线程
    void start_balancer();

    // 检查是否需要 rebalance
    void check_and_rebalance();

    // 执行 rebalance：根据各节点实际负载调整虚拟节点数
    void rebalance_logic();

private:
    HashConfig m_config;  // 配置参数

    // ----- 哈希环的核心数据结构 -----
    // m_keys: 排序后的哈希值数组（uint32_t 从小到大排列）
    //         通过 std::lower_bound 二分查找 O(log N) 定位
    // m_ring: 哈希值 → 节点地址的映射
    //         如 { 12345678: "127.0.0.1:8000", 23456789: "127.0.0.1:8001" }
    std::vector<uint32_t> m_keys;                     // 环上所有虚拟节点的哈希值（排序）
    std::unordered_map<uint32_t, std::string> m_ring; // 哈希值 → 真实节点地址

    // 记录每个节点的虚拟节点数量
    std::unordered_map<std::string, int> m_node_replicas;

    // 全局请求计数器（用于计算平均值和负载比例）
    std::atomic<long long> m_total_requests;

    // 每个节点的请求计数（用 shared_ptr 包装 atomic，因为要在读锁外更新）
    std::unordered_map<std::string, std::shared_ptr<std::atomic<long long>>> m_node_counts;

    // 读写锁：读操作共享锁，写操作独占锁
    mutable std::shared_timed_mutex m_rw_mtx;

    // 后台负载均衡线程
    std::thread m_balancer_thread;
    std::atomic<bool> m_stop_balancer;  // 停止信号（析构时设为 true）
};

#endif
