#include "Krpcapplication.h"
#include<cstdlib>
#include<unistd.h>

// ============================================================================
// 静态成员变量定义（类外定义，这是 C++ 的语法要求）
// ============================================================================
// 这三个变量在头文件中用 static 声明，必须在这里定义。
// 它们在整个程序生命周期中只有一份。
//
Krpcconfig KrpcApplication::m_config;                    // 全局配置对象
std::mutex KrpcApplication::m_mutex;                      // 保护单例的互斥锁
KrpcApplication* KrpcApplication::m_application = nullptr; // 单例指针（初始为空）

// ============================================================================
// Init — 框架初始化
// ============================================================================
//
// 【参数说明】
//   argc, argv：就是 main 函数的参数，直接传进来
//   示例命令行：./server -i ./bin/test.conf
//
// 【getopt 是什么？】
//   POSIX 标准库函数，用来解析命令行参数。
//   "i:" 表示 -i 选项后面必须跟一个参数值（冒号 = 必须有参数）。
//   例如 -i ./config.conf，optarg 就是 "./config.conf"
//
// 【执行流程】
//   1. 检查参数数量（至少需要 -i <file> 两个参数）
//   2. 用 getopt 解析 -i 参数，获取配置文件路径
//   3. 调用 Krpcconfig::LoadConfigFile 加载配置文件
//
void KrpcApplication::Init(int argc, char **argv) {
    // 至少需要程序名 + -i + 配置文件路径 = 3 个参数
    if (argc < 2) {
        std::cout << "格式: command -i <配置文件路径>" << std::endl;
        exit(EXIT_FAILURE);  // 没有配置文件，无法继续运行
    }

    int o;  // getopt 的返回值：解析到的选项字符（如 'i'），-1 表示解析完毕
    std::string config_file;

    // getopt(argc, argv, "i:") 循环解析命令行
    // "i:" = 有一个 -i 选项，且必须跟一个值
    // optarg = 全局变量，指向 -i 后面的参数值
    while (-1 != (o = getopt(argc, argv, "i:"))) {
        switch (o) {
            case 'i':  // 收到了 -i 选项
                config_file = optarg;  // optarg 指向配置文件路径
                break;
            case '?':  // 收到了未定义的选项（不是 -i）
                std::cout << "格式: command -i <配置文件路径>" << std::endl;
                exit(EXIT_FAILURE);
                break;
            case ':':  // -i 后面没跟参数
                std::cout << "格式: command -i <配置文件路径>" << std::endl;
                exit(EXIT_FAILURE);
                break;
            default:
                break;
        }
    }

    // 加载配置文件，解析 key=value 存入 m_config
    m_config.LoadConfigFile(config_file.c_str());
}

// ============================================================================
// GetInstance — 获取单例实例（线程安全）
// ============================================================================
//
// 【为什么加锁？】
//   多线程场景下，两个线程可能同时进入 GetInstance()：
//     线程A：发现 m_application == nullptr，准备 new
//     线程B：也发现 m_application == nullptr，也要 new
//   结果：new 了两次，内存泄露 + 状态不一致。
//   加锁保证：同一时刻只有一个线程能创建实例。
//
// 【atexit 是什么？】
//   C 标准库函数，注册一个函数在程序正常退出时自动调用。
//   避免了手动 delete 的麻烦，也不会忘记。
//
KrpcApplication &KrpcApplication::GetInstance() {
    std::lock_guard<std::mutex> lock(m_mutex);  // 加锁，作用域结束后自动释放

    if (m_application == nullptr) {              // 第一次调用才创建
        m_application = new KrpcApplication();   // 创建单例对象
        // 注册退出清理函数：程序 main 结束或 exit() 时自动调用 deleteInstance
        atexit(deleteInstance);
    }

    return *m_application;  // 返回引用（不是指针），调用者用 . 而不是 ->
}

// ============================================================================
// deleteInstance — atexit 注册的清理函数
// ============================================================================
void KrpcApplication::deleteInstance() {
    if (m_application) {           // 如果实例存在
        delete m_application;      // 销毁实例（调用析构函数 + 释放内存）
    }
}

// ============================================================================
// GetConfig — 获取全局配置对象
// ============================================================================
Krpcconfig& KrpcApplication::GetConfig() {
    return m_config;  // 返回静态成员的引用（整个程序唯一一份）
}
