#ifndef KRPC_CONNECT_POOL_H
#define KRPC_CONNECT_POOL_H

#include <string>
#include <unordered_map>
#include <atomic>
#include <mutex>
#include <memory>
#include "LockFreeQueue.h" // 引用之前写的无锁队列

// ============================================================================
// KrpcConnectPool — TCP 连接池（客户端复用与服务器之间的 TCP 连接）
// ============================================================================
//
// 【为什么需要连接池？】
//   每次 RPC 调用如果都新建 TCP 连接（三次握手）+ 用完关闭（四次挥手），
//   开销非常大（至少 1.5 个 RTT）。连接池"借出→用完→归还"模式避免了重复握手：
//
//     传统方式：每请求一次 → socket() → connect() → send/recv → close()
//     连接池　：每请求一次 → pop空闲fd → send/recv → push回池子
//
//   节省了 socket() + connect() + close() 的开销，QPS 可提升 5-10 倍。
//
// 【架构设计】
//   全局连接池是一个 map：
//     key   = "ip:port"（如 "127.0.0.1:8000"）
//     value = ConnectionBucket（该地址的连接桶）
//
//   每个桶包含：
//     - 一个无锁 MPMC 队列（存储空闲的 fd）
//     - 一个原子计数器（记录该地址总共建立了多少连接）
//
// 【使用流程】
//   客户端发 RPC：
//     1. BorrowConnection(ip, port)  → 从队列 pop 一个空闲 fd
//     2. send/recv 进行 RPC 调用
//     3. ReturnConnection(ip, port, fd) → 用完 push 回队列
//
//   如果队列为空且未达最大连接数 → 动态创建新连接（首次访问时发生）
//   生产环境建议调用 WarmUp() 提前建立连接（避免第一次请求等待握手）
//

// 每个 IP:Port 地址的连接桶
struct ConnectionBucket
{
    // 无锁队列：存放空闲的 socket 文件描述符（fd）
    // 生产者：ReturnConnection 把用完的 fd 放回来
    // 消费者：BorrowConnection 拿走一个空闲 fd
    std::unique_ptr<MPMCQueue<int>> free_fds;

    // 该地址当前已建立的连接总数（借出的 + 空闲的）
    // atomic 保证加减操作线程安全
    std::atomic<int> active_count;

    ConnectionBucket(size_t capacity)
        : free_fds(new MPMCQueue<int>(capacity)), active_count(0) {}
};

class KrpcConnectPool
{
public:
    // 单例
    static KrpcConnectPool &GetInstance();

    // 借用连接：从池中取一个空闲 fd（无锁 pop，极快）
    // 如果池子为空，会动态创建新连接
    // 返回值：成功返回 fd，失败返回 -1
    int BorrowConnection(const std::string &ip, uint16_t port);

    // 归还连接：把用完的 fd 放回池子
    // is_bad=true：这个连接已损坏（对端断开等），直接 close 不要放回池子
    void ReturnConnection(const std::string &ip, uint16_t port, int fd, bool is_bad = false);

    // 预热连接：提前建立 count 个连接
    // 在客户端启动时调用，避免第一次请求才建立连接
    void WarmUp(const std::string &ip, uint16_t port, int count);

private:
    KrpcConnectPool();
    ~KrpcConnectPool();

    int m_max_conn_per_node;  // 每个 IP:Port 最多建立多少连接（默认 1024）

    // 全局连接池：key="ip:port"，value=该地址的连接桶
    // 为什么用 raw pointer 而不是 unique_ptr？
    //   - 多个线程可能同时访问同一个桶，需要桶的地址稳定
    //   - 桶的生命周期 = 整个程序运行期（析构时统一清理）
    std::unordered_map<std::string, ConnectionBucket *> m_pools;

    // 全局互斥锁：仅用于创建新桶时加锁（Borrow/Return 走无锁队列，不经过这个锁）
    // 这就是连接池能做到高性能的关键：
    //   日常的借/还操作完全无锁，只在首次访问某地址时短暂加锁创建桶
    std::mutex m_global_mtx;
};

#endif
