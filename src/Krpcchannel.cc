#include "Krpcchannel.h"
#include "Krpcheader.pb.h"
#include "Krpcapplication.h"
#include "Krpccontroller.h"
#include <errno.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <arpa/inet.h>
#include "KrpcLogger.h"
#include "KrpcConnectPool.h"

// ============================================================================
// 全局原子计数器：生成唯一请求 ID
// ============================================================================
// 每个 RPC 请求分配一个递增的 ID，用作一致性哈希的 key。
// atomic<uint64_t> 保证 100 个线程同时递增也不会重复。
// fetch_add(1) 原子地返回旧值并加 1，类似 i++ 但线程安全。
//
static std::atomic<uint64_t> g_req_id{0};

// ============================================================================
// recv_exact — 从 socket 精确读取 size 个字节
// ============================================================================
//
// 【为什么需要这个函数？】
//   TCP 是流式协议（Stream），不是消息协议（Message）。
//   send 一次发送 100 字节，recv 可能分多次收到：先收 30，再收 70。
//   这个现象叫"粘包/半包问题"。
//   解决方案：循环 recv 直到读满 size 个字节（或连接断开/出错）。
//
// 【返回值】
//   >0      : 成功读取的字节数（应该等于 size）
//    0      : 对端关闭了连接（FIN）
//   -1      : 出错（非 EINTR）
//
// 【EINTR 是什么？】
//   recv 是阻塞系统调用，进程收到信号（SIGCHLD 等）时会被打断，返回 -1。
//   errno == EINTR 表示"被信号打断了，不是真正的错误"，应该重试。
//
ssize_t KrpcChannel::recv_exact(int fd, char *buf, size_t size) {
    size_t total_read = 0;  // 已读取的字节数

    while (total_read < size) {  // 还没读够，继续
        // recv 从 socket 读数据
        // 参数：fd, 缓冲区指针, 要读的字节数, 标志位
        ssize_t ret = recv(fd, buf + total_read, size - total_read, 0);

        if (ret == 0)
            return 0;       // 对端关闭连接（收到了 TCP FIN）
        if (ret == -1) {
            if (errno == EINTR)
                continue;   // 被信号打断，不是错误，重试
            return -1;      // 真正的错误（连接断开等）
        }

        total_read += ret;  // 累加已读字节数
    }
    return total_read;      // 读够了，返回
}

// ========================================================================
// CallMethod — RPC 客户端调用（完整流程）
// ========================================================================
//
// 【协议格式（线上字节流）】
//
//   请求包：
//   ┌────────────┬────────────┬──────────────────┬───────────────────┐
//   │ total_len  │ header_len │ RpcHeader(序列化) │ request_args(序列化)│
//   │  4字节(BE)  │  4字节(BE)  │  header_len字节   │  args_size字节      │
//   └────────────┴────────────┴──────────────────┴───────────────────┘
//
//   响应包：
//   ┌──────────────┬──────────────────────┐
//   │ response_len │ response(序列化)      │
//   │  4字节(BE)    │  response_len字节     │
//   └──────────────┴──────────────────────┘
//
//   BE = Big Endian（网络字节序，大端），用 htonl/ntohl 转换
//
// 【Step by Step】
//
void KrpcChannel::CallMethod(const ::google::protobuf::MethodDescriptor *method,
                             ::google::protobuf::RpcController *controller,
                             const ::google::protobuf::Message *request,
                             ::google::protobuf::Message *response,
                             ::google::protobuf::Closure *done)
{
    // ===== Step 1: 获取服务名和方法名 =====
    // method->service() 返回 ServiceDescriptor（服务的元信息）
    // name() 返回服务名，如 "UserServiceRpc"
    std::string service_name = method->service()->name();
    // method->name() 返回方法名，如 "Login"
    std::string method_name = method->name();

    // ===== Step 2: 初始化服务发现（只执行一次） =====
    // std::call_once + std::once_flag 保证 Init() 只被调用一次
    // 即使 100 个线程同时进入 CallMethod，也只有一个线程执行 Init()
    static std::once_flag init_flag;
    std::call_once(init_flag, []() { ServiceDiscovery::GetInstance().Init(); });

    // ===== Step 3: 生成路由 key（请求 ID），选择目标节点 =====
    // 递增请求 ID 作为一致性哈希的 key
    uint64_t req_id = g_req_id.fetch_add(1, std::memory_order_relaxed);
    std::string route_key = std::to_string(req_id);

    // 通过服务发现选择目标节点：ZK 获取节点列表 → 一致性哈希选一个
    // 返回格式："127.0.0.1:8000"
    std::string ip_port = ServiceDiscovery::GetInstance().GetTargetNode(service_name, route_key);
    if (ip_port.empty()) {
        controller->SetFailed("Hash ring returned empty node!");
        return;
    }

    // ===== Step 4: 解析 IP 和端口 =====
    size_t pos = ip_port.find(":");
    std::string target_ip = ip_port.substr(0, pos);           // "127.0.0.1"
    uint16_t target_port = atoi(ip_port.substr(pos + 1).c_str()); // 8000

    // ===== Step 5: 从连接池借一个 TCP 连接 =====
    // 优先走无锁队列（O(1)），队列空时才创建新连接
    int clientfd = KrpcConnectPool::GetInstance().BorrowConnection(target_ip, target_port);
    if (clientfd == -1) {
        controller->SetFailed("Borrow connection from pool failed!");
        return;
    }

    // ===== Step 6: 序列化请求、构造线上数据包 =====
    bool is_bad = false;  // 标记连接是否损坏（损坏的连接不会归还到池子）
    std::string args_str;

    // 序列化请求参数（protobuf Message → 二进制字符串）
    if (!request->SerializeToString(&args_str)) {
        controller->SetFailed("Serialize request fail");
        is_bad = true;  // 序列化失败，标记连接损坏（其实不是连接问题，但这里统一处理）
    } else {
        // ----- 构造 RPC 协议头 -----
        Krpc::RpcHeader krpcheader;
        krpcheader.set_service_name(service_name);   // 服务名
        krpcheader.set_method_name(method_name);      // 方法名
        krpcheader.set_args_size(args_str.size());     // 参数长度

        // 序列化协议头
        std::string rpc_header_str;
        krpcheader.SerializeToString(&rpc_header_str);

        // 计算各部分的长度
        uint32_t header_size = rpc_header_str.size();                // 协议头长度
        uint32_t total_len = 4 + header_size + args_str.size();      // 总长度 = 4(header_size自己) + header + args

        // htonl：Host TO Network Long（主机字节序 → 大端网络字节序）
        // 不同 CPU 的字节序不同（x86 是小端），网络协议必须统一用大端
        uint32_t net_total_len = htonl(total_len);
        uint32_t net_header_len = htonl(header_size);

        // 拼接完整请求包
        std::string send_rpc_str;
        send_rpc_str.reserve(4 + 4 + header_size + args_str.size());  // 预分配，避免多次扩容
        send_rpc_str.append((char *)&net_total_len, 4);   // [0~3]  总长度
        send_rpc_str.append((char *)&net_header_len, 4);  // [4~7]  协议头长度
        send_rpc_str.append(rpc_header_str);               // [8~?]  序列化的协议头
        send_rpc_str.append(args_str);                     // [?~?]  序列化的请求参数

        // ===== Step 7: 发送请求到服务端 =====
        // MSG_NOSIGNAL：防止对端关闭时内核发 SIGPIPE 信号杀死进程
        if (send(clientfd, send_rpc_str.c_str(), send_rpc_str.size(), MSG_NOSIGNAL) == -1) {
            controller->SetFailed("Send rpc request error!");
            is_bad = true;
        } else {
            // ===== Step 8: 接收响应 =====

            // 8.1 先收 4 字节的响应长度
            uint32_t response_len = 0;
            if (recv_exact(clientfd, (char *)&response_len, 4) != 4) {
                controller->SetFailed("Recv response header error!");
                is_bad = true;
            } else {
                // ntohl：Network TO Host Long（大端网络字节序 → 主机字节序）
                response_len = ntohl(response_len);

                // 8.2 根据长度接收响应体
                std::vector<char> recv_buf(response_len);
                if (recv_exact(clientfd, recv_buf.data(), response_len) != (ssize_t)response_len) {
                    controller->SetFailed("Recv response body error!");
                    is_bad = true;
                } else {
                    // 8.3 反序列化响应 → 填充 response 对象
                    // ParseFromArray：二进制 → protobuf Message
                    if (!response->ParseFromArray(recv_buf.data(), response_len)) {
                        controller->SetFailed("Parse response error!");
                        is_bad = true;
                    }
                    // ★ 到这里，RPC 调用成功完成！response 已被填充好数据
                }
            }
        }
    }

    // ===== Step 9: 归还连接到连接池 =====
    // is_bad=true  → 连接损坏，close 掉，不要放回池子
    // is_bad=false → 连接健康，放回无锁队列供下次复用
    KrpcConnectPool::GetInstance().ReturnConnection(target_ip, target_port, clientfd, is_bad);
}
