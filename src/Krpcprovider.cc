#include "Krpcprovider.h"
#include "Krpcapplication.h"
#include "Krpcheader.pb.h"
#include "KrpcLogger.h"
#include <iostream>

// ============================================================================
// KrpcClosure — RPC 回调闭包（protobuf Closure 的实现）
// ============================================================================
//
// 【什么是 Closure？】
//   protobuf 的 Service::CallMethod 需要传入一个 Closure* done，
//   业务逻辑执行完毕后调用 done->Run() 来发送响应。
//
//   KrpcClosure 包装了一个 std::function，在 Run() 中：
//     1. 执行回调函数（SendRpcResponse）
//     2. delete this（自毁，不需要手动释放）
//
// 【为什么在 Run() 里 delete this？】
//   回调是一次性的，执行完就没用了。
//   自毁避免了调用者忘记 delete 导致内存泄漏。
//   这是 C++ 中一种常见模式（如 Qt 的 deleteLater）。
//
class KrpcClosure : public google::protobuf::Closure
{
public:
    explicit KrpcClosure(std::function<void()> cb) : cb_(std::move(cb)) {}

    void Run() override
    {
        cb_();       // 1. 执行回调（发送响应）
        delete this; // 2. 自毁（回调只能执行一次）
    }

private:
    std::function<void()> cb_;  // 存储的回调函数
};

// ============================================================================
// NotifyService — 注册服务
// ============================================================================
//
// 【执行流程】
//   1. 从 protobuf Service 获取 ServiceDescriptor（服务的元信息）
//   2. 遍历服务的所有方法，收集 MethodDescriptor
//   3. 构建 ServiceInfo 存入 service_map
//
// 【protobuf 反射机制】
//   protobuf 生成的 Service 类自带"反射"（Reflection）能力：
//     - GetDescriptor() → ServiceDescriptor（这个服务叫什么？有哪些方法？）
//     - method(i) → MethodDescriptor（第 i 个方法叫什么？参数和返回值类型？）
//     - GetRequestPrototype(method).New() → 创建该方法的请求对象
//     不需要手动注册每个方法，protobuf 已经帮你生成好了元数据。
//
void KrpcProvider::NotifyService(google::protobuf::Service *service)
{
    ServiceInfo service_info;

    // 获取服务的描述信息
    const google::protobuf::ServiceDescriptor *psd = service->GetDescriptor();

    // 服务名：如 "UserServiceRpc"
    std::string service_name = psd->name();
    int method_count = psd->method_count();  // 这个服务有几个方法

    std::cout << "service_name=" << service_name << std::endl;

    // 遍历所有方法，收集到 method_map
    for (int i = 0; i < method_count; ++i)
    {
        const google::protobuf::MethodDescriptor *pmd = psd->method(i);
        std::string method_name = pmd->name();  // 如 "Login", "Register"
        std::cout << "method_name=" << method_name << std::endl;

        // 把方法名和方法描述符存入 map
        service_info.method_map.emplace(method_name, pmd);
    }

    service_info.service = service;                     // 保存 Service 指针
    service_map.emplace(service_name, service_info);    // 存入总表
}

// ============================================================================
// Run — 启动 RPC 服务
// ============================================================================
//
// 【执行流程】
//   1. 从配置文件读取 IP 和端口
//   2. 创建 Muduo TcpServer（4 个 I/O 线程）
//   3. 设置连接回调和消息回调
//   4. 启动 100 个 worker 线程的线程池
//   5. 连接 ZooKeeper，注册服务节点（临时节点）
//   6. 启动 TcpServer，进入事件循环（阻塞）
//
void KrpcProvider::Run()
{
    // 从配置读取服务端地址
    std::string ip = KrpcApplication::GetInstance().GetConfig().Load("rpcserverip");
    int port = atoi(KrpcApplication::GetInstance().GetConfig().Load("rpcserverport").c_str());

    // 创建 Muduo 地址对象
    muduo::net::InetAddress address(ip, port);

    // 创建 TcpServer：参数（事件循环、地址、服务器名称）
    // 用 shared_ptr 管理，因为 Muduo 内部也持有 shared_ptr
    std::shared_ptr<muduo::net::TcpServer> server = std::make_shared<muduo::net::TcpServer>(&event_loop, address, "KrpcProvider");

    // 设置回调函数（用 std::bind 绑定成员函数）
    server->setConnectionCallback(std::bind(&KrpcProvider::OnConnection, this, std::placeholders::_1));
    server->setMessageCallback(std::bind(&KrpcProvider::OnMessage, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));

    // 设置 I/O 线程数量为 4（accept + 收发数据）
    server->setThreadNum(4);

    // ★ 启动线程池：100 个 worker 线程执行业务逻辑
    // I/O 线程收到请求后投递给线程池，不阻塞网络 I/O
    m_thread_pool.start(100);

    // ----- 注册到 ZooKeeper -----
    ZkClient zkclient;
    zkclient.Start();  // 连接 ZK

    // 为每个服务创建 ZK 节点
    for (auto &sp : service_map)
    {
        // 父节点：/UserServiceRpc（持久节点，所有服务端实例共享）
        std::string service_path = "/" + sp.first;
        zkclient.Create(service_path.c_str(), nullptr, 0);  // 创建持久父节点

        // 子节点：/UserServiceRpc/127.0.0.1:8000（临时节点，断开自动删除）
        std::string ip_port = ip + ":" + std::to_string(port);
        std::string instance_path = service_path + "/" + ip_port;
        // ZOO_EPHEMERAL = 临时节点：服务端断开后 ZK 自动删除此节点
        zkclient.Create(instance_path.c_str(), ip_port.c_str(), ip_port.length(), ZOO_EPHEMERAL);
    }

    std::cout << "RpcProvider start service at ip:" << ip << " port:" << port << std::endl;

    // 启动 TcpServer（开始监听端口）
    server->start();

    // ★ 进入事件循环（阻塞！main 线程停在这里处理事件）
    // 相当于 while(true) { epoll_wait(...); }
    event_loop.loop();
}

// ============================================================================
// OnConnection — 客户端连接/断开回调
// ============================================================================
void KrpcProvider::OnConnection(const muduo::net::TcpConnectionPtr &conn)
{
    if (!conn->connected())
    {
        // 客户端断开连接，主动关闭这一端
        conn->shutdown();
    }
}

// ============================================================================
// OnMessage — 处理收到的 RPC 请求（服务端最核心的方法！）
// ============================================================================
//
// 【这个函数在 Muduo I/O 线程中被调用】
//   解析协议 → 查找服务 → 反序列化 → 投递到线程池
//
// 【为什么用 while 循环处理 buffer？】
//   Muduo 的 Buffer 可能包含多个请求（客户端短时间内发了多个），
//   或者半包数据（一个请求还没收完整）。
//   循环处理直到 buffer 不够一个完整包的长度。
//
// 【协议解析对照】
//   回顾 KrpcChannel 的发送格式：
//     [total_len 4B][header_len 4B][RpcHeader][args]
//   这里按相同格式解析：
//     1. 读 total_len
//     2. 读 header_len
//     3. 读 RpcHeader（header_len 字节）
//     4. 读 args（total_len - 4 - header_len 字节）
//
void KrpcProvider::OnMessage(const muduo::net::TcpConnectionPtr &conn, muduo::net::Buffer *buffer, muduo::Timestamp receive_time)
{
    // 循环处理：一次可能收到多个 RPC 请求，也可能不够一个完整包
    while (buffer->readableBytes() >= 4)  // 至少有 4 字节才能读 total_len
    {
        // ----- [1] 读取 total_len -----
        uint32_t total_len = 0;
        // buffer->peek() 返回可读数据的起始指针（不移动读位置）
        std::memcpy(&total_len, buffer->peek(), 4);
        total_len = ntohl(total_len);  // 网络字节序 → 主机字节序

        // 检查是否收到了完整的包
        // 还需要 4(total_len本身) + total_len(剩余内容) = 4+total_len 字节
        if (buffer->readableBytes() < 4 + total_len)
        {
            break;  // 包不完整（半包），等下一次数据到达再处理
        }

        buffer->retrieve(4);  // 跳过 total_len（已消费这 4 字节）

        // ----- [2] 读取 header_len -----
        uint32_t header_len = 0;
        const char *data_ptr = buffer->peek();  // 当前指针指向 header_len
        std::memcpy(&header_len, data_ptr, 4);
        header_len = ntohl(header_len);
        buffer->retrieve(4);  // 跳过 header_len

        // ----- [3] 读取并解析 RpcHeader -----
        std::string rpc_header_str(buffer->peek(), header_len);
        Krpc::RpcHeader krpcHeader;
        buffer->retrieve(header_len);  // 跳过 RpcHeader

        // ----- [4] 读取请求参数 -----
        // args_size = total_len - 4(header_len) - header_len(实际协议头)
        uint32_t args_size = total_len - 4 - header_len;
        std::string args_str(buffer->peek(), args_size);
        buffer->retrieve(args_size);  // 跳过 args

        // ----- [5] 解析协议头 -----
        if (!krpcHeader.ParseFromString(rpc_header_str))
        {
            std::cout << "header parse error" << std::endl;
            return;
        }

        // 获取服务名和方法名
        std::string service_name = krpcHeader.service_name();  // "UserServiceRpc"
        std::string method_name = krpcHeader.method_name();     // "Login"

        // ----- [6] 查找 service -----
        auto it = service_map.find(service_name);
        if (it == service_map.end())
        {
            std::cout << service_name << " is not exist!" << std::endl;
            return;
        }

        // ----- [7] 查找 method -----
        auto mit = it->second.method_map.find(method_name);
        if (mit == it->second.method_map.end())
        {
            std::cout << service_name << "." << method_name << " is not exist!" << std::endl;
            return;
        }

        // 获取 Service 对象和 MethodDescriptor
        google::protobuf::Service *service = it->second.service;
        const google::protobuf::MethodDescriptor *method = mit->second;

        // ----- [8] 动态创建 request 和 response 对象 -----
        // 通过 protobuf 反射机制创建，不需要知道具体类型
        // GetRequestPrototype(method) 返回该方法的请求类型原型
        // .New() 创建该类型的一个新实例（堆上分配）
        google::protobuf::Message *request = service->GetRequestPrototype(method).New();
        if (!request->ParseFromString(args_str))  // 反序列化请求参数
        {
            delete request;  // 解析失败，释放内存
            return;
        }

        google::protobuf::Message *response = service->GetResponsePrototype(method).New();

        // ----- [9] 创建回调（业务逻辑执行完后发送响应）-----
        // lambda 捕获：this, conn, response, request
        //   执行时：调用 SendRpcResponse 把 response 发回客户端
        google::protobuf::Closure *done = new KrpcClosure(
            [this, conn, response, request]()
            {
                this->SendRpcResponse(conn, response, request);
            });

        // ----- [10] ★ 投递到线程池执行（不阻塞 I/O 线程！）-----
        // 线程池的 run 方法接受一个 std::function<void()>
        // service->CallMethod 会调用业务逻辑（如 UserService::Login），
        // 业务逻辑执行完后调用 done->Run() 发送响应
        m_thread_pool.run([service, method, request, response, done]() {
            service->CallMethod(method, nullptr, request, response, done);
        });
    }
}

// ============================================================================
// SendRpcResponse — 发送 RPC 响应给客户端
// ============================================================================
//
// 【为什么需要这个单独的方法？】
//   响应发送必须在 I/O 线程中执行，但我们的业务逻辑在 worker 线程中执行。
//   好消息：Muduo 的 conn->send() 是线程安全的！
//   它会自动把发送任务转回 I/O 线程执行，所以 worker 线程可以直接调用。
//
// 【响应格式】
//   回顾 KrpcChannel 的接收格式，服务端发送的格式是对应的：
//     [response_len 4B(BE)][response(序列化)]
//
void KrpcProvider::SendRpcResponse(const muduo::net::TcpConnectionPtr &conn, google::protobuf::Message *response, google::protobuf::Message *request)
{
    std::string response_str;
    if (response->SerializeToString(&response_str))  // 序列化响应
    {
        uint32_t len = response_str.size();
        uint32_t net_len = htonl(len);  // 转大端

        // 拼接响应包
        std::string send_buf;
        send_buf.resize(4 + len);                       // 预分配
        std::memcpy(&send_buf[0], &net_len, 4);         // [0~3] 长度
        std::memcpy(&send_buf[4], response_str.data(), len); // [4~?] 序列化数据

        // ★ Muduo 的 conn->send 是线程安全的
        // 内部会把发送任务交给 I/O 线程执行
        conn->send(send_buf);
    }
    else
    {
        LOG(ERROR) << "serialize response error!";
    }

    // 清理动态创建的 request 和 response 对象
    delete response;
    delete request;
}

// ============================================================================
// 析构函数：清理资源
// ============================================================================
KrpcProvider::~KrpcProvider()
{
    std::cout << "~KrpcProvider()" << std::endl;

    // 清理所有注册的 Service 对象
    for (auto &sp : service_map)
    {
        if (sp.second.service != nullptr)
        {
            delete sp.second.service;
            sp.second.service = nullptr;
        }
    }

    // 退出事件循环
    event_loop.quit();
}
