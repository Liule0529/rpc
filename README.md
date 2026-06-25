# Krpc — 轻量级 C++ RPC 框架

> 基于 Protobuf + Muduo + ZooKeeper 的高性能 RPC 框架，适合 C++ 后端学习。

[![C++14](https://img.shields.io/badge/C%2B%2B-14-blue)](https://isocpp.org/)
[![Linux](https://img.shields.io/badge/platform-Linux-lightgrey)]()

---

## ✨ 特性

- **自定义 RPC 协议** — 基于 Protobuf 序列化，自定义协议头承载服务名/方法名
- **ZooKeeper 服务注册与发现** — 服务端注册临时节点，客户端 Watcher 实时感知上下线
- **一致性哈希负载均衡** — 虚拟节点 + 自适应 rebalance，节点变化迁移最小化
- **无锁连接池** — MPMC 无锁队列管理 TCP 长连接，100 线程并发借还无竞争
- **I/O 与业务线程分离** — Muduo 4 个 I/O 线程 + 100 个 worker 线程池
- **即用型预热** — 客户端启动时预建连接，首次请求零等待

---

## 🏗️ 架构

```
 ┌─────────────┐                          ┌─────────────┐
 │   Client    │                          │   Server    │
 │             │  5. send RPC request     │             │
 │ KrpcChannel │ ──────────────────────→  │ KrpcProvider│
 │             │ ←──────────────────────  │             │
 │             │  6. recv RPC response    │   ┌───────┐ │
 │      │      │                          │   │Thread │ │
 │      ↓      │                          │   │ Pool  │ │
 │  Service    │    ┌──────────┐          │   └───────┘ │
 │ Discovery ──┼──→ │ ZooKeeper│ ←────────┼── Register │
 │             │    └──────────┘          │             │
 │      ↓      │                          └─────────────┘
 │ Consistent  │
 │   Hash      │
 │      ↓      │
 │  Connect    │
 │   Pool      │
 └─────────────┘
```

## 🔩 依赖

| 组件 | 版本 | 用途 |
|------|------|------|
| Protobuf | ≥ 3.21 | 消息序列化 & RPC 接口定义 |
| Muduo | 2.x | Reactor 网络库（TcpServer + EventLoop） |
| ZooKeeper C Client | 3.9+ | 服务注册与发现 |
| glog | 0.6+ | 日志 |

## 📂 目录

```
.
├── src/
│   ├── include/           # 头文件（11 个）
│   │   ├── ConsistentHash.h
│   │   ├── Krpcapplication.h
│   │   ├── Krpcchannel.h
│   │   ├── Krpcconfig.h
│   │   ├── KrpcConnectPool.h
│   │   ├── Krpccontroller.h
│   │   ├── KrpcLogger.h
│   │   ├── Krpcprovider.h
│   │   ├── LockFreeQueue.h
│   │   ├── ServiceDiscovery.h
│   │   └── zookeeperutil.h
│   ├── *.cc                # 源文件（9 个）
│   └── Krpcheader.proto    # RPC 协议头定义
├── example/
│   ├── callee/Kserver.cc   # 服务端示例
│   ├── caller/Kclient.cc   # 客户端示例（100 线程压测）
│   └── user.proto          # 用户服务定义
├── bin/
│   ├── server              # 编译产物
│   ├── client              # 编译产物
│   └── test.conf           # 配置文件
└── CMakeLists.txt
```

## ⚡ 快速开始

### 1. 确保 ZooKeeper 运行

```bash
# 检查 ZK 是否在 2181 端口监听
echo stat | nc 127.0.0.1 2181
```

### 2. 编译

```bash
cd Krpc-main
mkdir -p build && cd build
cmake .. && make -j$(nproc)
```

### 3. 启动服务端

```bash
./bin/server -i ./bin/test.conf
```

### 4. 启动客户端（压测）

```bash
./bin/client -i ./bin/test.conf
```

**预期输出：**

```
[ConnectPool] WarmUp complete: 100 connections ready for 127.0.0.1:8000
zookeeper_init success
[ConsistentHash] 节点列表已全量更新，共计 1 个节点。
Total requests: 100000
Success count: 100000
Fail count: 0
Elapsed time: 5.38 seconds
QPS: 18557
```

## ⚙️ 配置

`bin/test.conf`：

```ini
rpcserverip=127.0.0.1
rpcserverport=8000
zookeeperip=127.0.0.1
zookeeperport=2181
```

## 📖 阅读源码指南

推荐按依赖顺序阅读，每一层是下一层的基础：

```
1. Krpcheader.proto + user.proto          协议定义
2. Krpcconfig → KrpcLogger → LockFreeQueue   基础工具
3. zookeeperutil                              ZK 封装
4. KrpcApplication → ConsistentHash          框架入口 + 哈希算法
5. Krpccontroller → KrpcConnectPool → ServiceDiscovery  客户端组件
6. 🔥 KrpcChannel + KrpcProvider              核心 RPC 通道（对照看）
7. Kserver.cc + Kclient.cc                    示例验证
```

## 🔧 自定义服务

1. 定义 `.proto` 文件
2. `protoc --cpp_out=. your_service.proto` 生成代码
3. 服务端：继承生成的 Service 基类，重写 RPC 方法
4. 客户端：用生成的 Stub 发起远程调用

## 📝 协议格式

```
请求包: [total_len 4B][header_len 4B][RpcHeader][request_args]
响应包: [response_len 4B][response]

RpcHeader {
    bytes service_name = 1;   // 服务名
    bytes method_name  = 2;   // 方法名
    uint32 args_size   = 3;   // 参数长度
}
```

## 🙏 致谢

本项目为学习 C++ RPC 框架原理的练手之作，参考了以下项目与资料：

- [Google Protobuf](https://github.com/protocolbuffers/protobuf)
- [Muduo 网络库](https://github.com/chenshuo/muduo)
- [Apache ZooKeeper](https://zookeeper.apache.org/)

## 📄 License

MIT
