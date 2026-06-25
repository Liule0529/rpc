#include "Krpcapplication.h"
#include "../user.pb.h"
#include "Krpccontroller.h"
#include <iostream>
#include <atomic>
#include <thread>
#include <chrono>
#include "KrpcLogger.h"
#include "KrpcConnectPool.h"

// ============================================================================
// Kclient.cc — RPC 客户端示例（Caller：调用方）
// ============================================================================
//
// 【这个文件演示了什么？】
//   如何用 Krpc 框架调用远程 RPC 服务。
//   这是一个高并发压测客户端：100 个线程，每个发 1000 次 Login 请求。
//
// 【运行方式】
//   ./client -i ../bin/test.conf
//
// 【关键要点】
//   1. 每个线程创建自己的 stub（protobuf 生成的客户端代理）
//   2. 每次调用前必须 controller.Reset()（清除上一次的失败状态）
//   3. 预热连接池（WarmUp）能大幅提升 QPS
//   4. STUB_OWNS_CHANNEL 让 stub 自动管理 KrpcChannel 的生命周期
//

// send_request：每个线程执行的函数
// thread_id         : 线程编号
// success_count     : 成功计数器（atomic，多线程安全）
// fail_count        : 失败计数器（atomic，多线程安全）
// requests_per_thread : 每个线程发送多少次请求
//
void send_request(int thread_id, std::atomic<int> &success_count, std::atomic<int> &fail_count, int requests_per_thread)
{
    // ★ 创建 stub（客户端代理）
    // UserServiceRpc_Stub 由 protobuf 根据 .proto 自动生成
    //
    // STUB_OWNS_CHANNEL 的作用：
    //   stub 析构时会自动 delete 传入的 KrpcChannel 指针
    //   如果不传这个标志，需要自己管理 channel 的生命周期
    //
    // KrpcChannel 是 RPC 通道，stub 的所有远程调用都通过它发给服务端
    Kuser::UserServiceRpc_Stub stub(new KrpcChannel(false), google::protobuf::Service::STUB_OWNS_CHANNEL);

    // 构造请求参数
    Kuser::LoginRequest request;
    request.set_name("zhangsan");  // 设置用户名
    request.set_pwd("123456");     // 设置密码

    // 准备响应对象（protobuf Message，调用后会被填充）
    Kuser::LoginResponse response;

    // 创建控制器（跟踪每次调用的成功/失败状态）
    Krpccontroller controller;

    // 循环发送 N 次请求
    for (int i = 0; i < requests_per_thread; ++i)
    {
        // ★ 【关键】每次请求前必须重置控制器！
        // 如果不 Reset，上一次调用如果失败了（m_failed=true），
        // 后续所有调用的 controller.Failed() 都会返回 true，
        // 导致成功请求也被判断为失败。
        controller.Reset();

        // ★ 发起 RPC 调用！底层会经过：
        //   stub.Login → KrpcChannel::CallMethod → 服务发现 → 连接池 → send/recv
        stub.Login(&controller, &request, &response, nullptr);

        // 判断调用结果
        if (controller.Failed())
        {
            // 调用失败（网络错误、序列化失败、解析失败等）
            // 失败时不要频繁打印 cout，会严重拖慢多线程性能，改成计数
            fail_count++;
        }
        else
        {
            // 调用成功，检查业务错误码
            if (int{} == response.result().errcode())  // errcode==0 表示业务成功
            {
                success_count++;
            }
            else
            {
                fail_count++;  // 业务逻辑失败（如密码错误）
            }
        }
    }
}

int main(int argc, char **argv)
{
    // Step 1: 初始化框架（加载配置文件）
    KrpcApplication::Init(argc, argv);

    // Step 2: 初始化日志
    FLAGS_logbufsecs = 5;  // glog 每 5 秒刷新一次日志（减少磁盘 I/O）
    KrpcLogger logger("MyRPC");

    // Step 3: 从配置读取服务端地址
    std::string ip = KrpcApplication::GetConfig().Load("rpcserverip");
    uint16_t port = atoi(KrpcApplication::GetConfig().Load("rpcserverport").c_str());

    // ===== Step 4: ★ 预热连接池 =====
    // 这是高性能的关键！
    // 如果不预热，第一批请求会触发 connect() 三次握手，
    // 延迟从微秒级飙升到毫秒级，QPS 断崖式下跌。
    //
    // 预热后，100 个 TCP 连接已经在池子里等待，
    // 请求来直接 send/recv，零等待。
    //
    const int thread_count = 100;  // 和线程数一致，每个线程预分配一个连接
    KrpcConnectPool::GetInstance().WarmUp(ip, port, thread_count);

    const int requests_per_thread = 1000;  // 每个线程发 1000 次

    std::vector<std::thread> threads;
    std::atomic<int> success_count(0);     // 成功计数（atomic 线程安全）
    std::atomic<int> fail_count(0);        // 失败计数

    auto start_time = std::chrono::high_resolution_clock::now();  // 开始计时

    // ===== Step 5: 启动 100 个线程并发发请求 =====
    for (int i = 0; i < thread_count; i++)
    {
        threads.emplace_back([argc, argv, i, &success_count, &fail_count, requests_per_thread]()
                             { send_request(i, success_count, fail_count, requests_per_thread); });
    }

    // Step 6: 等待所有线程完成
    for (auto &t : threads)
    {
        t.join();
    }

    auto end_time = std::chrono::high_resolution_clock::now();
    std::chrono::duration<double> elapsed = end_time - start_time;

    // ===== Step 7: 输出压测结果 =====
    LOG(INFO) << "Total requests: " << thread_count * requests_per_thread;  // 100 * 1000 = 100,000
    LOG(INFO) << "Success count: " << success_count;
    LOG(INFO) << "Fail count: " << fail_count;
    LOG(INFO) << "Elapsed time: " << elapsed.count() << " seconds";
    LOG(INFO) << "QPS: " << (thread_count * requests_per_thread) / elapsed.count();  // 每秒请求数

    return 0;
}
