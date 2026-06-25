#ifndef _zookeeperutil_h_
#define _zookeeperutil_h_

#include<semaphore.h>
#include<zookeeper/zookeeper.h>
#include <vector>
#include <string>

// ============================================================================
// ZkClient — ZooKeeper 客户端封装
// ============================================================================
//
// 【什么是 ZooKeeper？】
//   ZooKeeper（简称 ZK）是一个分布式协调服务，核心功能：
//     1. 存储数据（类似一个树形文件系统，每个节点叫 znode）
//     2. 监控节点变化（Watcher 机制：节点创建/删除时通知客户端）
//   在本项目中，ZK 的作用是"服务注册中心"：
//     - 服务端启动时，把自己的 IP:Port 注册到 ZK（创建临时节点）
//     - 客户端调用时，从 ZK 查询服务端的 IP:Port（获取子节点数据）
//
// 【ZooKeeper 的树形结构（本项目）】
//   /UserServiceRpc              ← 根节点（持久节点，服务名）
//     ├── /127.0.0.1:8000        ← 临时节点（服务端注册的地址）
//     ├── /127.0.0.1:8001        ← 临时节点（另一个服务端实例）
//     └── /127.0.0.1:8002        ← 临时节点
//
//   - 持久节点：即使服务端断开，节点也不会消失
//   - 临时节点（EPHEMERAL）：服务端断开连接后自动删除，客户端 Watcher 能感知到
//
// 【重要概念 — Watcher 回调】
//   Watcher 是 ZK 的通知机制。客户端可以对某个节点注册 Watcher，
//   当该节点的子节点发生变化时（新增/删除），ZK 主动回调客户端的函数。
//   本项目利用这个实现：服务端上下线 → 客户端自动感知 → 更新本地负载均衡器
//
class ZkClient
{
public:
    ZkClient();
    ~ZkClient();

    // 连接到 ZooKeeper 服务器（阻塞等待连接成功）
    // 从配置文件中读取 zookeeperip 和 zookeeperport
    void Start();

    // 在 ZK 中创建一个 znode 节点
    // path   : 节点路径，如 "/UserServiceRpc/127.0.0.1:8000"
    // data   : 节点存储的数据，如 "127.0.0.1:8000"
    // datalen: 数据的长度
    // state  : 0=持久节点，ZOO_EPHEMERAL=临时节点（服务端断开后自动删除）
    void Create(const char* path,const char* data,int datalen,int state=0);

    // 获取指定路径节点的值
    // 例如 GetData("/UserServiceRpc/127.0.0.1:8000") 返回 "127.0.0.1:8000"
    std::string GetData(const char* path);

    // 获取指定路径的所有子节点
    // path      : 父节点路径，如 "/UserServiceRpc"
    // fn        : Watcher 回调函数，当子节点变化时 ZK 会调用它
    // cbContext : 传递给回调函数的上下文参数（本项目传服务名）
    // 返回值    : 所有子节点存储的数据列表，如 ["127.0.0.1:8000", "127.0.0.1:8001"]
    std::vector<std::string> GetChildren(const char* path, watcher_fn fn, void* cbContext);

private:
    // ZooKeeper 客户端句柄（zookeeper_init 返回）
    // 所有 ZK 操作都通过这个句柄进行
    zhandle_t* m_zhandle;
};
#endif
