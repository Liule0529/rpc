#include <iostream>
#include <string>
#include "../user.pb.h"
#include "Krpcapplication.h"
#include "Krpcprovider.h"

// ============================================================================
// Kserver.cc — RPC 服务端示例（Callee：被调用方）
// ============================================================================
//
// 【这个文件演示了什么？】
//   如何用 Krpc 框架把一个本地 C++ 服务变成可远程调用的 RPC 服务。
//   总共只需要 4 步：
//     1. 继承 protobuf 生成的 Service 基类，重写 RPC 方法
//     2. main 中 Init 框架
//     3. 创建 KrpcProvider，注册你的 Service
//     4. 调用 provider.Run() 启动
//
// 【运行方式】
//   ./server -i ../bin/test.conf
//

/*
UserService 原本是一个本地服务，提供了 Login 和 Register 方法。
现在通过继承 protobuf 生成的 UserServiceRpc，这些方法可以被远程调用。
*/
class UserService : public Kuser::UserServiceRpc  // ★ 继承自 protobuf 自动生成的 RPC 服务基类
{
public:
    // ----- 本地业务逻辑（纯业务代码，不关心 RPC）-----
    bool Login(std::string name, std::string pwd)
    {
        // 模拟查数据库耗时 5 毫秒
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        // 真实场景这里会查数据库、验证密码等
        return true; // 模拟登录成功
    }

    // ----- RPC 方法重写（框架调用的入口）-----
    // 这个方法的签名由 protobuf 根据 .proto 文件自动生成。
    //
    // 参数说明：
    //   controller : RPC 控制器（可以 SetFailed 返回错误）
    //   request    : 客户端发来的请求参数（LoginRequest，含 name + pwd）
    //   response   : 要返回给客户端的响应（LoginResponse，我们要填充它）
    //   done       : 回调闭包，处理完成后必须调用 done->Run()！
    //
    void Login(::google::protobuf::RpcController *controller,
               const ::Kuser::LoginRequest *request,
               ::Kuser::LoginResponse *response,
               ::google::protobuf::Closure *done)
    {
        // Step 1: 从请求中提取参数
        std::string name = request->name();
        std::string pwd = request->pwd();

        // Step 2: 调用本地业务逻辑（和 RPC 无关，纯业务代码）
        bool login_result = Login(name, pwd);

        // Step 3: 填充响应
        Kuser::ResultCode *code = response->mutable_result();
        code->set_errcode(0);                 // 错误码 0 = 成功
        code->set_errmsg("");                 // 错误信息为空
        response->set_success(login_result);  // 登录结果

        // Step 4: ★ 必须调用 done->Run()！
        // 框架收到这个调用后，会自动：
        //   1. 序列化 response 对象
        //   2. 通过 TCP 连接发送回客户端
        //   3. delete request 和 response 对象
        //   4. delete done（KrpcClosure 的自毁机制）
        done->Run();
    }
};

int main(int argc, char **argv)
{
    // Step 1: 初始化框架（解析命令行 -i 参数，加载配置文件）
    KrpcApplication::Init(argc, argv);

    // Step 2: 创建 RPC 服务提供者（内部创建 Muduo TcpServer）
    KrpcProvider provider;

    // Step 3: 注册服务 — 把 UserService 发布出去
    // NotifyService 内部会用 protobuf 反射扫描 UserService 的所有方法，
    // 存入 service_map 供 OnMessage 查找调用
    provider.NotifyService(new UserService());

    // Step 4: 启动服务（阻塞！会一直运行直到进程被杀死）
    // 内部做：
    //   1. 创建 TcpServer 监听 127.0.0.1:8000
    //   2. 连接 ZooKeeper 注册临时节点
    //   3. 进入事件循环等待客户端请求
    provider.Run();

    return 0;
}
