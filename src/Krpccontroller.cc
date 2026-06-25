#include "Krpccontroller.h"

// 构造函数：初始化为"未失败"状态
Krpccontroller::Krpccontroller() {
    m_failed = false;   // 初始：没有失败
    m_errText = "";     // 初始：没有错误信息
}

// 重置控制器：清空失败状态和错误信息
// ★ 每次 RPC 调用前都应该调用此方法
void Krpccontroller::Reset() {
    m_failed = false;
    m_errText = "";
}

// 判断调用是否失败
bool Krpccontroller::Failed() const {
    return m_failed;
}

// 获取错误描述文本
std::string Krpccontroller::ErrorText() const {
    return m_errText;
}

// 标记调用失败，并记录原因
void Krpccontroller::SetFailed(const std::string &reason) {
    m_failed = true;      // 标记失败
    m_errText = reason;   // 记录原因（如 "connect error"、"protobuf parse error"）
}

// ----- 以下功能为 protobuf RpcController 接口要求，目前未实现 -----

// 发起取消调用（预留接口）
void Krpccontroller::StartCancel() {
    // 未实现。如果要实现，可以用 atomic<bool> 设置取消标志，
    // 然后在 KrpcChannel::CallMethod 中检查这个标志来中断连接。
}

// 判断是否已被取消
bool Krpccontroller::IsCanceled() const {
    return false;  // 当前永远返回 false（取消功能未实现）
}

// 注册取消时的回调函数（预留接口）
void Krpccontroller::NotifyOnCancel(google::protobuf::Closure* callback) {
    // 未实现。如果要实现，可以保存 callback，
    // 在 StartCancel 被调用后执行 callback->Run()。
}
