#ifndef _Krpcchannel_h_
#define _Krpcchannel_h_

#include <google/protobuf/service.h>
#include <unistd.h>
#include "ServiceDiscovery.h"

// ============================================================================
// KrpcChannel — RPC 客户端通道（整个框架最核心的类！）
// ============================================================================
//
// 【这个类做什么？】
//   KrpcChannel 继承自 protobuf 的 RpcChannel，实现了 CallMethod 方法。
//   当客户端代码调用 stub.Login(&controller, &request, &response, nullptr) 时，
//   protobuf 生成的 stub 内部会调用 channel_->CallMethod(...)，
//   这就是本类的核心方法。
//
// 【一次完整 RPC 调用的流程（客户端视角）】
//
//   客户端代码：
//     KrpcChannel channel;
//     UserServiceRpc_Stub stub(&channel);
//     stub.Login(&controller, &request, &response, nullptr);
//       ↓
//     stub 内部调用 → channel.CallMethod(...)
//       ↓
//   本类 CallMethod 的执行步骤：
//     [Step 1] 从 MethodDescriptor 获取服务名和方法名
//              → "UserServiceRpc" 和 "Login"
//     [Step 2] 调用 ServiceDiscovery::GetTargetNode() 选择目标节点
//              → 返回 "127.0.0.1:8000"
//     [Step 3] 从连接池 BorrowConnection 获取一个 TCP fd
//              → 可能走无锁队列拿空闲连接，或新建连接
//     [Step 4] 构造协议头 RpcHeader(service_name, method_name, args_size)
//              并序列化请求参数
//     [Step 5] 拼接完整的请求包（线上格式）：
//              [total_len 4字节][header_len 4字节][RpcHeader][请求参数]
//     [Step 6] send() 发送 → recv() 接收响应
//     [Step 7] 解析响应 → 填充 response 对象
//     [Step 8] 归还连接到连接池
//
//   ★ 这就是整个 RPC 框架的"调用链"！理解了它就理解了框架。
//
class KrpcChannel : public google::protobuf::RpcChannel
{
public:

    KrpcChannel(bool connectNow = false) {}

    // 析构函数（当前不做额外清理，连接由连接池统一管理）
    virtual ~KrpcChannel() override {}

    // ========================================================================
    // CallMethod — RPC 调用的核心方法
    // ========================================================================
    // 参数说明：
    //   method     : 方法的元信息（包含服务名、方法名）
    //   controller : 调用控制器（用于报告成功/失败）
    //   request    : 请求消息（protobuf Message）
    //   response   : 响应消息（protobuf Message，调用后会被填充）
    //   done       : 回调函数（异步调用时使用，本项目使用同步调用，传 nullptr）
    //
    void CallMethod(const ::google::protobuf::MethodDescriptor *method,
                    ::google::protobuf::RpcController *controller,
                    const ::google::protobuf::Message *request,
                    ::google::protobuf::Message *response,
                    ::google::protobuf::Closure *done) override;

private:
    // 可靠读取：从 socket 精确读取 size 个字节（处理粘包/半包）
    // TCP 是流式协议，一次 recv 可能不够，需要循环读
    ssize_t recv_exact(int fd, char *buf, size_t size);
};

#endif
