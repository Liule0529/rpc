#ifndef SERVICE_DISCOVERY_H
#define SERVICE_DISCOVERY_H

#include "zookeeperutil.h"
#include "ConsistentHash.h"
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <shared_mutex> // 引入读写锁头文件

// ============================================================================
// ServiceDiscovery — 客户端服务发现（ZooKeeper + 一致性哈希）
// ============================================================================
//
// 【这个类做什么？】
//   客户端要调用 RPC 时，只知道"我要调 UserServiceRpc 的 Login 方法"，
//   但不知道 UserServiceRpc 部署在哪些机器上。
//   这个类负责：
//     1. 从 ZK 拉取某服务的所有可用节点（IP:Port 列表）
//     2. 用一致性哈希从这些节点中选一个（负载均衡）
//     3. 监听 ZK 节点变化，自动更新哈希环（服务端上下线即时感知）
//
// 【调用流程】
//   1. Init() → 连接 ZK
//   2. GetTargetNode("UserServiceRpc", "req_12345")
//      → 如果本地有 UserServiceRpc 的哈希环 → 直接查环选节点
//      → 如果没有 → 去 ZK 拉取节点列表 → 建环 → 选节点
//   3. ZK Watcher 回调 → 节点变化 → 重建环
//
// 【为什么服务发现要和负载均衡放在一起？】
//   这是常见的设计模式（如 Dubbo 的 Registry + LoadBalance）。
//   获取节点列表后立刻要做负载均衡选择一个节点，两个操作天然在一起。
//   分开的话需要额外的数据结构来协调，反而更复杂。
//
class ServiceDiscovery
{
public:
    // 单例
    static ServiceDiscovery &GetInstance();

    // 初始化：连接 ZooKeeper 服务器
    void Init();

    // 根据服务名和请求 key，返回一个目标节点的地址
    // service_name: 如 "UserServiceRpc"
    // key: 用于一致性哈希的 key，如递增的请求 ID
    // 返回: "127.0.0.1:8000"
    std::string GetTargetNode(const std::string &service_name, const std::string &key);

private:
    ServiceDiscovery() = default;
    ~ServiceDiscovery() = default;
    ServiceDiscovery(const ServiceDiscovery &) = delete;
    ServiceDiscovery &operator=(const ServiceDiscovery &) = delete;

    // ZK 客户端
    ZkClient m_zkClient;

    // 【核心数据结构1】服务名 → 一致性哈希环
    // "UserServiceRpc" → ConsistentHash(节点列表)
    std::unordered_map<std::string, std::unique_ptr<ConsistentHash>> m_chash_map;

    // 【核心数据结构2】服务名 → 节点列表缓存
    // "UserServiceRpc" → ["127.0.0.1:8000", "127.0.0.1:8001"]
    std::unordered_map<std::string, std::vector<std::string>> m_nodes_cache;

    // 读写锁：保护上面两个 map
    // 查询用 shared_lock（并发读），更新用 unique_lock（独占写）
    std::shared_timed_mutex m_rw_mtx;

    // ZK Watcher 回调：子节点变化时自动调用
    // 参数 watcherCtx 传递 this 指针，回调中恢复 ServiceDiscovery 对象
    static void WatcherCallback(zhandle_t *zh, int type, int state, const char *path, void *watcherCtx);

    // 更新本地缓存（ZK 检测到变化时调用）
    void UpdateCacheLocked(const std::string &service_name, const std::string &path);
};

#endif
