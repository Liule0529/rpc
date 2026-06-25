#ifndef _Krpccontroller_H
#define _Krpccontroller_H

#include<google/protobuf/service.h>
#include<string>

// ============================================================================
// Krpccontroller — RPC 调用控制器
// ============================================================================
//
// 【作用】
//   每次 RPC 调用都有一个 Krpccontroller 对象，用于：
//     1. 跟踪调用是成功还是失败（m_failed）
//     2. 记录失败原因（m_errText）
//     3. 提供取消调用的接口（StartCancel/IsCanceled，当前未实现）
//
// 【为什么继承 google::protobuf::RpcController？】
//   Protobuf 定义了 RpcController 抽象接口，所有的 protobuf RPC 方法
//   都需要传入一个 RpcController*。我们继承它来实现自己的错误处理逻辑。
//
// 【使用模式】
//   客户端每次调用 RPC 前，必须 Reset() 控制器！
//   否则上一次调用的失败状态会影响下一次判断：
//
//     Krpccontroller controller;
//     stub.Login(&controller, &request, &response, nullptr);
//     if (controller.Failed()) { ... }  // 第一次调用可能失败
//
//     controller.Reset();  // ★ 重要：清空失败状态
//     stub.Login(&controller, &request, &response, nullptr);
//     if (controller.Failed()) { ... }  // 第二次调用独立判断
//
class Krpccontroller:public google::protobuf::RpcController
{
public:
    Krpccontroller();

    // 重置控制器状态（每次 RPC 调用前必须调用！）
    void Reset();

    // 判断当前 RPC 调用是否失败
    bool Failed() const;

    // 获取错误信息
    std::string ErrorText() const;

    // 设置失败状态并记录原因
    void SetFailed(const std::string &reason);

    // ----- 以下三个方法用于取消 RPC 调用（目前未实现）-----
    // StartCancel: 发起取消（异步通知服务端停止处理）
    void StartCancel();

    // IsCanceled: 查询是否已被取消
    bool IsCanceled() const;

    // NotifyOnCancel: 注册取消时的回调函数
    void NotifyOnCancel(google::protobuf::Closure* callback);

private:
    bool m_failed;              // RPC 调用是否失败
    std::string m_errText;      // 失败时的错误描述
};

#endif
