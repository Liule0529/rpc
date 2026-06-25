#ifndef _Krpcapplication_H
#define _Krpcapplication_H
#include "Krpcconfig.h"
#include "Krpcchannel.h"
#include  "Krpccontroller.h"
#include<mutex>

// ============================================================================
// KrpcApplication — RPC 框架的总入口（单例模式）
// ============================================================================
//
// 【作用】
//   这是整个 RPC 框架的"启动器"，负责：
//     1. 解析命令行参数（-i 配置文件路径）
//     2. 加载配置文件
//     3. 提供全局唯一的配置对象给框架其他模块使用
//
// 【为什么用单例模式？】
//   单例（Singleton）：全局只有一个实例。
//   原因：配置文件只需要加载一次，所有模块共享同一份配置。
//   如果用全局变量，初始化顺序不确定（C++ 的 static initialization order fiasco）。
//   单例模式保证在第一次使用时才创建，且线程安全。
//
// 【线程安全 — 双检锁（Double-Checked Locking）】
//   GetInstance() 用 mutex 保护：
//     if (m_application == nullptr)  // 第一次检查（无锁）
//        加锁
//        if (m_application == nullptr)  // 第二次检查（有锁）
//            创建实例
//   实际代码简化了（直接在锁内检查），对启动阶段性能影响可忽略。
//
// 【使用方式】
//   // 在 main 函数第一行调用
//   KrpcApplication::Init(argc, argv);
//   // 之后任何地方都可以获取配置
//   std::string ip = KrpcApplication::GetInstance().GetConfig().Load("rpcserverip");
//
class KrpcApplication
{
    public:
    // 初始化框架：解析命令行参数 -i <配置文件>，加载配置
    static void Init(int argc,char **argv);

    // 获取单例实例（线程安全）
    static KrpcApplication & GetInstance();

    // 获取配置对象（方便各模块查询配置项）
    static Krpcconfig& GetConfig();

    private:
    // 全局唯一的配置对象
    static Krpcconfig m_config;

    // 全局唯一的单例指针（初始为 nullptr）
    static KrpcApplication * m_application;

    // 保护单例创建的互斥锁
    static std::mutex m_mutex;

    // 构造函数私有化：外部不能 new，只能通过 GetInstance()
    KrpcApplication(){}
    ~KrpcApplication(){}

    // 删除拷贝构造和移动构造：禁止复制单例
    KrpcApplication(const KrpcApplication&)=delete;
    KrpcApplication(KrpcApplication&&)=delete;

    // 程序退出时自动调用的清理函数（atexit 注册）
    static void deleteInstance();
};
#endif
