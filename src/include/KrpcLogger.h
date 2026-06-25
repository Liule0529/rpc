#ifndef KRPC_LOG_H
#define KRPC_LOG_H
#include<glog/logging.h>
#include<string>

// ============================================================================
// KrpcLogger — 日志模块（基于 Google glog 的 RAII 封装）
// ============================================================================
//
// 【什么是 RAII？】
//   Resource Acquisition Is Initialization（资源获取即初始化）
//   核心思想：把资源的生命周期绑定到对象的生命周期上。
//     - 构造对象时 → 获取资源（这里：初始化 glog）
//     - 析构对象时 → 释放资源（这里：关闭 glog）
//   好处：不会忘记释放资源，即使程序异常退出也能自动清理。
//
// 【什么是 glog？】
//   Google 开源的 C++ 日志库，支持：
//     - 多级别日志：INFO（普通信息）、WARNING（警告）、ERROR（错误）、FATAL（致命）
//     - 自动添加时间戳、线程号、文件名
//     - 彩色输出（开启 FLAGS_colorlogtostderr）
//
// 【为什么包装一层而不是直接用 glog？】
//   1. RAII 自动管理：构造时 Init，析构时 Shutdown，不用手动调用
//   2. 统一接口：框架里所有日志都走 KrpcLogger，以后换日志库只改这一个文件
//   3. 线程安全：glog 本身线程安全，多线程打日志不会串行
//
// 【使用方式】
//   在 main 函数中创建一个 KrpcLogger 对象即可：
//     int main(int argc, char** argv) {
//         KrpcLogger logger(argv[0]);  // 自动初始化 glog
//         KrpcLogger::Info("Server started.");  // 静态方法，方便全局使用
//         ...
//     }  // logger 析构，自动关闭 glog
//
class KrpcLogger
{
public:
    // 构造函数：初始化 glog
    // argv0：通常是程序的名称（argv[0]），glog 用它来生成日志文件名
    explicit KrpcLogger(const char *argv0)
    {
        google::InitGoogleLogging(argv0);  // 初始化 glog 库
        FLAGS_colorlogtostderr=true;       // 启用彩色日志输出（终端看更直观）
        FLAGS_logtostderr=true;            // 日志输出到标准错误（stderr），而不是写文件
                                           // 开发阶段设 true 方便看；生产环境可改为 false 写文件
    }

    // 析构函数：关闭 glog
    ~KrpcLogger(){
        google::ShutdownGoogleLogging();   // 清理 glog，刷新缓冲区
    }

    // ----- 四个静态日志方法，分别对应不同的严重级别 -----

    // INFO：普通运行信息（"服务启动成功"、"接收到请求"等）
    static void Info(const std::string &message)
    {
        LOG(INFO)<<message;  // LOG(INFO) 是 glog 提供的宏，支持 << 流式输出
    }

    // WARNING：警告信息（"连接超时重试"、"配置项缺失使用默认值"等）
    static void Warning(const std::string &message){
        LOG(WARNING)<<message;
    }

    // ERROR：错误信息（"请求处理失败"、"文件打开失败"等）
    static void ERROR(const std::string &message){
        LOG(ERROR)<<message;
    }

    // FATAL：致命错误（"无法连接 ZooKeeper"、"内存分配失败"等）
    // 注意：glog 的 LOG(FATAL) 除了记录日志，还会终止程序（abort）！
    static void Fatal(const std::string& message) {
        LOG(FATAL) << message;  // 比 ERROR 更严重，打出日志后程序崩溃
    }

private:
    // 禁用拷贝构造和赋值 — KrpcLogger 应该是唯一的
    // 如果允许拷贝，可能导致多次 ShutdownGoogleLogging，行为未定义
    KrpcLogger(const KrpcLogger&)=delete;
    KrpcLogger& operator=(const KrpcLogger&)=delete;
};

#endif
