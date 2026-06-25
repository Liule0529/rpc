#include "ServiceDiscovery.h"
#include "KrpcLogger.h"

// ============================================================================
// GetInstance — 单例（Meyers Singleton）
// ============================================================================
ServiceDiscovery &ServiceDiscovery::GetInstance()
{
    static ServiceDiscovery instance;
    return instance;
}

// ============================================================================
// Init — 连接 ZK
// ============================================================================
void ServiceDiscovery::Init()
{
    m_zkClient.Start();  // 阻塞等待 ZK 连接成功
}

// ============================================================================
// GetTargetNode — 获取目标节点（最重要的客户端方法）
// ============================================================================
//
// 【设计核心 — 为什么不在锁内访问 ZK？】
//   ZK 网络请求（GetChildren）是阻塞操作，可能需要几十到几百毫秒。
//   如果在持有锁的情况下去请求 ZK，所有查询线程都会被阻塞，
//   整个客户端就"卡住"了。
//
//   正确做法：
//     1. 先用读锁快速检查：本地有没有这个服务的哈希环？
//     2. 有 → 直接查环返回（最快路径，几微秒）
//     3. 没有 → 释放锁 → 去 ZK 拉取 → 拿到数据后加写锁 → 建环 → 查环返回
//
//   ★ 这就是"锁外 I/O"原则：永远不要在持锁时做网络请求或磁盘 I/O！
//
std::string ServiceDiscovery::GetTargetNode(const std::string &service_name, const std::string &key)
{
    {
        // 第一步：读锁快速检查
        std::shared_lock<std::shared_timed_mutex> read_lock(m_rw_mtx);
        if (m_chash_map.find(service_name) != m_chash_map.end())
        {
            // 该服务的哈希环已存在，直接查环（O(log N) 二分查找）
            return m_chash_map[service_name]->GetTargetNode(key);
        }
    }  // ★ 读锁自动释放

    // 第二步：去 ZK 拉取节点列表（无锁状态，不阻塞其他线程！）
    std::string path = "/" + service_name;  // ZK 路径，如 "/UserServiceRpc"
    // GetChildren 会阻塞等待 ZK 响应，同时注册 Watcher 回调
    std::vector<std::string> new_nodes = m_zkClient.GetChildren(path.c_str(), WatcherCallback, this);

    {
        // 第三步：拿到数据后，加写锁更新本地缓存
        std::unique_lock<std::shared_timed_mutex> write_lock(m_rw_mtx);

        // ★ 双重检查（Double-Checked Locking）：
        // 在我去 ZK 拉数据期间，另一个线程可能已经初始化了这个服务的哈希环
        if (m_chash_map.find(service_name) == m_chash_map.end())
        {
            // 创建新的一致性哈希环
            m_chash_map[service_name] = std::unique_ptr<ConsistentHash>(new ConsistentHash());
            // 全量填充节点列表
            m_chash_map[service_name]->UpdateNodes(new_nodes);
            // 缓存节点列表
            m_nodes_cache[service_name] = new_nodes;
        }
        // 查环返回
        return m_chash_map[service_name]->GetTargetNode(key);
    }
}

// ============================================================================
// WatcherCallback — ZK 子节点变化时的回调函数
// ============================================================================
//
// 【触发条件】
//   当 ZK 上某服务节点下的子节点发生变化时（服务端上线/下线），
//   ZK 的 I/O 线程会调用这个函数。
//
// 【注意】
//   这个函数运行在 ZK 的 I/O 线程中，不是我们的业务线程！
//   所以同样遵循"不要持锁做 I/O"原则：
//     1. 解析出服务名
//     2. 去 ZK 拉取最新的子节点列表（网络 I/O）
//     3. 加写锁，更新一致性哈希环
//
void ServiceDiscovery::WatcherCallback(zhandle_t *zh, int type, int state, const char *path, void *watcherCtx)
{
    if (type == ZOO_CHILD_EVENT)  // 只关心子节点变化事件
    {
        // 从上下文恢复 ServiceDiscovery 实例
        // watcherCtx 在 GetChildren 时传入的 this 指针
        ServiceDiscovery *sd = static_cast<ServiceDiscovery *>(watcherCtx);

        std::string path_str = path;                   // 如 "/UserServiceRpc"
        std::string service_name = path_str.substr(1); // 去掉前面的 / → "UserServiceRpc"

        // ★ 千万不要在这里持锁！先做阻塞网络请求
        // 重新注册 watcher 并获取最新的子节点列表
        // （ZK 的 watcher 是一次性的，触发后需要重新注册）
        std::vector<std::string> new_nodes = sd->m_zkClient.GetChildren(path_str.c_str(), WatcherCallback, sd);

        // 拿到数据后，加写锁更新哈希环
        std::unique_lock<std::shared_timed_mutex> lock(sd->m_rw_mtx);
        if (sd->m_chash_map.find(service_name) != sd->m_chash_map.end()) {
            // 全量更新哈希环（清空旧数据 → 重新添加所有节点 → 排序）
            sd->m_chash_map[service_name]->UpdateNodes(new_nodes);
        }
        sd->m_nodes_cache[service_name] = new_nodes;  // 更新缓存
    }
}
