#ifndef _Krpcprovider_H__
#define _Krpcprovider_H__
#include "google/protobuf/service.h"
#include "zookeeperutil.h"
#include <muduo/net/TcpServer.h>
#include <muduo/net/EventLoop.h>
#include <muduo/net/InetAddress.h>
#include <muduo/net/TcpConnection.h>
#include <muduo/base/ThreadPool.h>
#include <google/protobuf/descriptor.h>
#include <functional>
#include <string>
#include <unordered_map>

// ============================================================================
// KrpcProvider — RPC 服务端（提供服务、接收并处理 RPC 请求）
// ============================================================================
//
// 【这个类做什么？】
//   KrpcProvider 是 RPC 框架的服务端核心：
//     1. 注册服务：NotifyService() 把 protobuf Service 注册进来
//     2. 启动服务：Run() 启动 Muduo TcpServer 监听端口
//     3. 注册到 ZK：把自己的 IP:Port 注册到 ZooKeeper（服务发现）
//     4. 处理请求：OnMessage() 解析协议、查找服务方法、调用业务逻辑
//     5. 返回响应：SendRpcResponse() 序列化响应并发送回客户端
//
// 【架构组件】
//
//   Muduo 网络库的角色：
//     - EventLoop     : 事件循环（类似 epoll 的封装），驱动所有 I/O
//     - TcpServer     : TCP 服务器，管理监听和连接
//     - 4 个 I/O 线程  : 负责 accept 新连接 + 收发数据
//     - ThreadPool    : 100 个 worker 线程，执行业务逻辑（不阻塞 I/O 线程）
//
//   ★ I/O 线程和 Worker 线程分离是高并发服务器的经典设计：
//     I/O 线程只负责收发字节流（快），Worker 线程负责业务逻辑（可能慢）。
//     如果让 I/O 线程执行业务逻辑，一个慢请求就会阻塞所有连接的数据收发。
//
// 【一次 RPC 请求的服务端处理流程】
//
//   客户端发来数据包
//     ↓
//   Muduo I/O 线程接收数据 → 调用 OnMessage 回调
//     ↓
//   OnMessage:
//     [1] 解析协议头 total_len → header_len → RpcHeader → args
//     [2] 查 service_map 找到对应的 service 和 method
//     [3] 动态创建 request 和 response 对象
//     [4] 反序列化 request
//     [5] 投递到线程池：m_thread_pool.run(...)
//         ↓
//   Worker 线程执行：
//     service->CallMethod(method, nullptr, request, response, done)
//       ↓
//     业务代码（如 UserService::Login）执行
//       ↓
//     业务代码调用 done->Run()
//       ↓
//     KrpcClosure::Run() → SendRpcResponse()
//       ↓
//     Muduo 线程安全的 conn->send() 发送响应给客户端
//
class KrpcProvider
{
public:
    // 注册服务：把一个 protobuf Service 的所有方法注册到 service_map
    // 示例：NotifyService(new UserService())
    void NotifyService(google::protobuf::Service* service);

    // 析构函数：清理注册的 Service 对象，停止事件循环
    ~KrpcProvider();

    // 启动 RPC 服务：
    //   1. 创建 Muduo TcpServer 监听端口
    //   2. 连接 ZK 并注册服务节点
    //   3. 进入事件循环（阻塞）
    void Run();

private:
    // Muduo 事件循环（"发动机"，驱动所有网络 I/O）
    muduo::net::EventLoop event_loop;

    // Muduo 线程池：100 个 worker 线程执行业务逻辑
    // 在构造函数初始化列表中创建，在 Run() 中 start
    muduo::ThreadPool m_thread_pool;

    // ----- service_map：服务注册表 -----
    // key   = 服务名（如 "UserServiceRpc"）
    // value = ServiceInfo{ service 指针, method_map }
    //
    // method_map:
    //   key   = 方法名（如 "Login"）
    //   value = MethodDescriptor（方法的元信息，包含参数类型等）
    //
    struct ServiceInfo
    {
        google::protobuf::Service* service;     // protobuf 生成的 Service 对象
        std::unordered_map<std::string, const google::protobuf::MethodDescriptor*> method_map;
    };
    std::unordered_map<std::string, ServiceInfo> service_map;

    // Muduo 连接回调：客户端连接/断开时调用
    void OnConnection(const muduo::net::TcpConnectionPtr& conn);

    // Muduo 消息回调：收到客户端数据时调用（最核心的服务端方法）
    void OnMessage(const muduo::net::TcpConnectionPtr& conn, muduo::net::Buffer* buffer, muduo::Timestamp receive_time);

    // 发送 RPC 响应给客户端
    void SendRpcResponse(const muduo::net::TcpConnectionPtr& conn, google::protobuf::Message* response, google::protobuf::Message* request);
};
#endif
