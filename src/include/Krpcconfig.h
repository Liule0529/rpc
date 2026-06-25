#ifndef _Krpcconfig_h
#define _Krpcconfig_h
#include <unordered_map>
#include <string>

// ============================================================================
// Krpcconfig — RPC 框架的配置文件解析器
// ============================================================================
//
// 【作用】
//   读取配置文件（如 bin/test.conf），解析里面的 key=value 配置项，
//   供框架其他模块查询（比如服务器端口、ZooKeeper 地址等）。
//
// 【为什么需要配置文件而不是硬编码？】
//   如果 IP 和端口写死在代码里，换个环境（开发→测试→生产）就要重新编译。
//   用配置文件可以在不重新编译的情况下修改参数，这是工业级程序的基本要求。
//
// 【配置文件格式】
//   每行一个配置项，格式：key=value
//   支持 # 开头的注释行
//   支持空格（会自动 trim）
//
//   示例（bin/test.conf）：
//     rpcserverip=127.0.0.1      ← RPC 服务端 IP
//     rpcserverport=8000         ← RPC 服务端端口
//     zookeeperip=127.0.0.1      ← ZooKeeper IP
//     zookeeperport=2181         ← ZooKeeper 端口
//
class Krpcconfig{
    public:
    // 加载配置文件：逐行读取，解析 key=value，存入 map
    void LoadConfigFile(const char *config_file);

    // 查询配置项：根据 key 返回对应的 value，找不到返回空字符串
    std::string Load(const std::string &key);

    private:
    // 存储所有配置项的哈希表
    // key=配置项名（如 "rpcserverport"）, value=配置项值（如 "8000"）
    std::unordered_map<std::string, std::string> config_map;

    // 工具函数：去掉字符串首尾的空格（原地修改）
    void Trim(std::string &read_buf);
};
#endif
