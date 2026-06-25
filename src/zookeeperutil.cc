#include "zookeeperutil.h"
#include "Krpcapplication.h"
#include <mutex>
#include "KrpcLogger.h"
#include <condition_variable>

// ============================================================================
// 全局变量：用于同步等待 ZooKeeper 连接成功
// ============================================================================
// 问题：zookeeper_init 是异步的，调用后立即返回，此时连接可能还没建立。
// 解决：使用条件变量（condition_variable），
//       当 global_watcher 收到连接成功事件后，通知等待的线程继续执行。
//
std::mutex cv_mutex;             // 配合条件变量使用的互斥锁
std::condition_variable cv;      // 条件变量：主线程在此等待，watcher 线程通知
bool is_connected = false;       // 连接状态标志

// ============================================================================
// global_watcher — ZooKeeper 全局观察器回调函数
// ============================================================================
// 当 ZK 连接状态发生变化时，ZK 的 I/O 线程会调用这个函数。
//
// 参数说明：
//   zh       : ZK 句柄
//   type     : 事件类型（ZOO_SESSION_EVENT = 会话事件）
//   status   : 连接状态（ZOO_CONNECTED_STATE = 已连接）
//   path     : 触发事件的节点路径
//   watcherCtx: 用户自定义上下文（这里未使用）
//
// 【执行流程】
//   zookeeper_init 后，ZK 内部线程异步连接服务器，
//   连接成功后回调 global_watcher(type=SESSION_EVENT, status=CONNECTED)，
//   然后设置 is_connected=true 并通知主线程。
//
void global_watcher(zhandle_t *zh, int type, int status, const char *path, void *watcherCtx) {
    if (type == ZOO_SESSION_EVENT) {           // 会话事件（连接/断开/过期等）
        if (status == ZOO_CONNECTED_STATE) {   // 连接成功
            std::lock_guard<std::mutex> lock(cv_mutex);
            is_connected = true;               // 标记连接成功
        }
        // 注意：断开连接（ZOO_EXPIRED_SESSION_STATE 等）这里没有处理
        // 生产环境应该处理重连逻辑
    }
    cv.notify_all();  // 无论什么事件都通知等待线程（主线程在 cv.wait 处等待）
}

// 构造函数：初始化句柄为空
ZkClient::ZkClient() : m_zhandle(nullptr) {}

// 析构函数：关闭 ZK 连接
ZkClient::~ZkClient() {
    if (m_zhandle != nullptr) {
        zookeeper_close(m_zhandle);  // 关闭与 ZK 服务器的连接
    }
}

// ============================================================================
// Start — 连接到 ZooKeeper 服务器
// ============================================================================
//
// 【执行流程】
//   1. 从配置文件读取 ZK 的 IP 和端口
//   2. 调用 zookeeper_init 创建客户端句柄（异步！调用后马上返回）
//   3. 在主线程中使用条件变量阻塞等待，直到 global_watcher 通知连接成功
//
void ZkClient::Start() {
    // 从配置文件读取 ZK 服务器地址
    // 调用链：KrpcApplication::GetInstance() → Krpcconfig::Load("zookeeperip")
    std::string host = KrpcApplication::GetInstance().GetConfig().Load("zookeeperip");
    std::string port = KrpcApplication::GetInstance().GetConfig().Load("zookeeperport");
    std::string connstr = host + ":" + port;  // 拼接成 "ip:port" 格式

    // zookeeper_init：初始化 ZK 客户端，返回句柄
    // 参数：服务器地址，全局 watcher 函数，超时时间(ms)，客户端ID，上下文，标志位
    // 注意：这个函数是异步的，调用后立即返回，连接过程在后台线程中完成
    //       所以后面需要 cv.wait 等待连接成功
    m_zhandle = zookeeper_init(connstr.c_str(), global_watcher, 6000, nullptr, nullptr, 0);
    if (nullptr == m_zhandle) {
        LOG(ERROR) << "zookeeper_init error";  // 内存分配失败等极端情况
        exit(EXIT_FAILURE);
    }

    // 阻塞等待连接成功
    // unique_lock 比 lock_guard 更灵活，支持配合条件变量使用（可以解锁）
    std::unique_lock<std::mutex> lock(cv_mutex);
    // cv.wait：释放锁并阻塞，直到被 notify 唤醒
    // 第二个参数是 lambda：返回 true 时唤醒（不阻塞），返回 false 时继续等待
    // 这里等 global_watcher 设置 is_connected=true
    cv.wait(lock, [] { return is_connected; });
    LOG(INFO) << "zookeeper_init success";
}

// ============================================================================
// Create — 在 ZK 中创建节点
// ============================================================================
//
// 【执行流程】
//   1. 先检查节点是否已存在（zoo_exists）
//   2. 如果不存在（ZNONODE），则创建
//   3. 如果创建失败，退出程序（因为服务注册失败意味着服务不可用）
//
// 【state 参数说明】
//   0              = 持久节点，即使客户端断开也不会删除
//   ZOO_EPHEMERAL  = 临时节点，客户端断开后自动删除（服务注册必须用这个！）
//
void ZkClient::Create(const char *path, const char *data, int datalen, int state) {
    char path_buffer[128];       // 用于接收实际创建的节点路径
    int bufferlen = sizeof(path_buffer);

    // 第一步：检查节点是否已存在
    int flag = zoo_exists(m_zhandle, path, 0, nullptr);
    if (flag == ZNONODE) {  // 节点不存在才创建（幂等性保证）
        // zoo_create：创建 znode
        // 参数：句柄，路径，数据，数据长度，ACL（访问控制），创建模式，输出路径缓冲，缓冲长度
        flag = zoo_create(m_zhandle, path, data, datalen,
                          &ZOO_OPEN_ACL_UNSAFE,  // ACL：开放权限（不做权限控制）
                          state,                  // 0=持久，ZOO_EPHEMERAL=临时
                          path_buffer, bufferlen);
        if (flag == ZOK) {
            LOG(INFO) << "znode create success... path:" << path;
        } else {
            LOG(ERROR) << "znode create failed... path:" << path;
            exit(EXIT_FAILURE);  // 服务注册失败，不能正常工作，直接退出
        }
    }
    // 如果节点已存在，什么都不做（可能是之前注册的残留，或者多个服务端共享同一路径）
}

// ============================================================================
// GetData — 获取节点的值
// ============================================================================
std::string ZkClient::GetData(const char *path) {
    char buf[64] = {0};         // 接收数据的缓冲区
    int bufferlen = sizeof(buf);

    // zoo_get：获取 znode 的数据
    int flag = zoo_get(m_zhandle, path, 0, buf, &bufferlen, nullptr);
    if (flag != ZOK) {
        LOG(ERROR) << "zoo_get error";
        return "";  // 返回空字符串，调用者会做判空处理
    }
    return buf;
}

// ============================================================================
// GetChildren — 获取子节点列表 + 注册 Watcher
// ============================================================================
//
// 【为什么用 wget_children（带 watch）而不是普通的 get_children？】
//   zoo_wget_children = zoo_get_children + 注册 Watcher
//   注册 Watcher 后，当该节点的子节点发生变化（新增/删除），
//   ZK 会自动回调 fn 函数。
//   这样客户端就能实时感知服务端的上线和下线，不需要轮询！
//
// 【参数说明】
//   path     : 父节点路径，如 "/UserServiceRpc"
//   fn       : Watcher 回调函数，子节点变化时 ZK 调用它
//   cbContext: 传给回调函数的上下文，本项目传服务名（用来区分是哪个服务的变化）
//
// 【执行流程】
//   1. 调用 zoo_wget_children 获取子节点列表 + 注册 Watcher
//   2. 遍历每个子节点，拼接完整路径（如 "/UserServiceRpc/127.0.0.1:8000"）
//   3. 获取每个子节点的数据（即 IP:Port）
//   4. 返回所有数据组成的列表
//
std::vector<std::string> ZkClient::GetChildren(const char* path, watcher_fn fn, void* cbContext) {
    struct String_vector nodes;  // ZK C API 返回的字符串数组

    // zoo_wget_children：获取子节点 + 注册 Watcher
    int flag = zoo_wget_children(m_zhandle, path, fn, cbContext, &nodes);

    std::vector<std::string> vec;
    if (flag == ZOK) {
        // 遍历每个子节点
        for (int i = 0; i < nodes.count; ++i) {
            // 拼接完整路径
            std::string child_path = std::string(path);
            if (child_path.back() != '/') child_path += "/";  // 统一加 /
            child_path += nodes.data[i];  // 如 child_path = "/UserServiceRpc/127.0.0.1:8000"

            // 获取子节点的数据（IP:Port）
            std::string data = GetData(child_path.c_str());
            if (!data.empty()) {
                vec.push_back(data);  // 收集所有节点的数据
            }
        }
        // ZK C API 要求手动释放 String_vector 的内存
        deallocate_String_vector(&nodes);
    } else {
        LOG(ERROR) << "zoo_wget_children error, path: " << path;
    }

    return vec;  // 返回所有子节点的数据
}
