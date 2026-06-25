#include "KrpcConnectPool.h"
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include "KrpcLogger.h"

// 每个 IP:Port 最多建立 1024 个长连接
// 必须是 2 的幂次方（MPMCQueue 要求）
static const int MAX_CONN_SIZE = 1024;

// ============================================================================
// GetInstance — 单例（线程安全的静态局部变量）
// ============================================================================
// C++11 保证：static 局部变量的初始化是线程安全的！
// 编译器自动加锁，第一个线程初始化，后续线程直接返回。
// 这是 C++11 最简单、最安全的单例写法（Meyers Singleton）。
//
KrpcConnectPool &KrpcConnectPool::GetInstance() {
    static KrpcConnectPool instance;
    return instance;
}

KrpcConnectPool::KrpcConnectPool() : m_max_conn_per_node(MAX_CONN_SIZE) {}

// ============================================================================
// 析构函数：清理所有连接
// ============================================================================
KrpcConnectPool::~KrpcConnectPool() {
    std::lock_guard<std::mutex> lock(m_global_mtx);
    for (auto &pair : m_pools) {
        int fd;
        // 遍历无锁队列，把所有空闲的 fd 都关闭
        while (pair.second->free_fds->pop(fd)) {
            close(fd);
        }
        delete pair.second;  // 释放桶
    }
}

// ============================================================================
// WarmUp — 预热连接池
// ============================================================================
//
// 【为什么需要预热？】
//   如果不用预热，第一批 RPC 请求来的时候连接池是空的，
//   BorrowConnection 要临时创建连接（socket + connect + TCP_NODELAY），
//   前几个请求的延迟会很高（几十毫秒的 TCP 握手）。
//   预热在程序启动时建立好所有连接，让每个请求都有"即用"的连接。
//
// 【示例】
//   KrpcConnectPool::GetInstance().WarmUp("127.0.0.1", 8000, 100);
//   → 预先建立 100 个 TCP 连接到 127.0.0.1:8000
//
void KrpcConnectPool::WarmUp(const std::string &ip, uint16_t port, int count) {
    std::string key = ip + ":" + std::to_string(port);  // 构造 key
    ConnectionBucket *bucket = nullptr;

    // 1. 确保该地址的 Bucket 存在（不存在则创建）
    {
        std::lock_guard<std::mutex> lock(m_global_mtx);
        auto it = m_pools.find(key);
        if (it == m_pools.end()) {
            bucket = new ConnectionBucket(MAX_CONN_SIZE);
            m_pools[key] = bucket;
        } else {
            bucket = it->second;
        }
    }  // 锁释放，后续操作不持锁（不阻塞其他线程访问连接池）

    int success_count = 0;

    // 2. 循环建立连接
    for (int i = 0; i < count; ++i) {
        // 达到最大连接数限制，停止
        if (bucket->active_count.load() >= m_max_conn_per_node) break;

        // socket()：创建一个 TCP socket
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd == -1) continue;  // 创建失败，跳过

        // 设置 TCP_NODELAY：禁用 Nagle 算法
        // Nagle 算法会把小包攒成大包再发送（增加延迟，减少包数量）
        // 但对于 RPC，延迟比包数量更重要，必须禁用！
        int opt = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt));

        // 设置目标地址
        struct sockaddr_in addr;
        addr.sin_family = AF_INET;                     // IPv4
        addr.sin_port = htons(port);                   // 端口（主机字节序 → 网络字节序）
        addr.sin_addr.s_addr = inet_addr(ip.c_str());  // IP（点分十进制 → 32位整数）

        // connect()：三次握手
        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            // 连接成功：原子增加计数 + 推入无锁队列
            bucket->active_count.fetch_add(1);
            if (!bucket->free_fds->push(fd)) {
                // 队列满了（理论上 active_count 控制不会发生，但仍做防御）
                close(fd);
                bucket->active_count.fetch_sub(1);
            } else {
                success_count++;
            }
        } else {
            close(fd);  // 连接失败，直接关闭
        }
    }
    LOG(INFO) << "[ConnectPool] WarmUp complete: " << success_count
              << " connections ready for " << key;
}

// ============================================================================
// BorrowConnection — 借用连接
// ============================================================================
//
// 【策略：先取空闲，不行再创建】
//   1. 从无锁队列 pop 一个空闲 fd（最快路径，微秒级）
//   2. 如果队列为空 + 未达最大连接数 → 动态创建新连接
//   3. 如果已达上限 → 返回 -1
//
int KrpcConnectPool::BorrowConnection(const std::string &ip, uint16_t port) {
    std::string key = ip + ":" + std::to_string(port);

    ConnectionBucket *bucket = nullptr;
    {
        // 短暂加锁获取/创建桶
        std::lock_guard<std::mutex> lock(m_global_mtx);
        auto it = m_pools.find(key);
        if (it == m_pools.end()) {
            bucket = new ConnectionBucket(MAX_CONN_SIZE);
            m_pools[key] = bucket;
        } else {
            bucket = it->second;
        }
    }

    int fd = -1;

    // ★ 第一步：尝试从无锁队列拿（最快路径！WarmUp 过的连接都在这里）
    if (bucket->free_fds->pop(fd)) {
        return fd;  // 拿到了空闲连接，直接返回
    }

    // ★ 第二步：队列为空，动态创建新连接
    // active_count < MAX → 还可以创建
    if (bucket->active_count.load(std::memory_order_relaxed) < m_max_conn_per_node) {
        // fetch_add 返回旧值，如果旧值 < MAX，说明还有配额
        if (bucket->active_count.fetch_add(1) < m_max_conn_per_node) {
            fd = socket(AF_INET, SOCK_STREAM, 0);
            int opt = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt));

            struct sockaddr_in addr;
            addr.sin_family = AF_INET;
            addr.sin_port = htons(port);
            addr.sin_addr.s_addr = inet_addr(ip.c_str());

            if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
                return fd;  // 新建连接成功
            } else {
                // 连接失败，回滚计数
                close(fd);
                bucket->active_count.fetch_sub(1);
                return -1;
            }
        } else {
            // 另一个线程捷足先登，占了最后的位置，回滚
            bucket->active_count.fetch_sub(1);
        }
    }
    return -1;  // 连接池已满且无空闲连接
}

// ============================================================================
// ReturnConnection — 归还连接
// ============================================================================
//
// 【参数说明】
//   is_bad = false（默认）：连接是好的，放回队列供后续请求复用
//   is_bad = true：连接已损坏（比如对端断开、协议错误等），直接 close 销毁
//
void KrpcConnectPool::ReturnConnection(const std::string &ip, uint16_t port, int fd, bool is_bad) {
    std::string key = ip + ":" + std::to_string(port);

    ConnectionBucket *bucket = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_global_mtx);
        auto it = m_pools.find(key);
        if (it != m_pools.end()) bucket = it->second;
    }

    if (!bucket) {
        close(fd);  // bucket 不存在（异常情况），直接关
        return;
    }

    if (is_bad) {
        // 坏连接：直接关闭，减少计数
        close(fd);
        bucket->active_count.fetch_sub(1);
    } else {
        // 好连接：尝试放回无锁队列
        if (!bucket->free_fds->push(fd)) {
            // 队列满了（异常），直接关闭
            close(fd);
            bucket->active_count.fetch_sub(1);
        }
        // 注意：push 成功后 active_count 不变
        // 因为这个 fd 仍然"活着"，只是从"使用中"变成了"空闲"
    }
}
