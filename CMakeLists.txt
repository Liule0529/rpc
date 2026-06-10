cmake_minimum_required(VERSION 3.10)
project(Krpc)

# C++标准
set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 生成 compile_commands.json，方便 VSCode/clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# 解决 alignas(64) 的警告
add_compile_options(-faligned-new)

# 查找 protobuf
find_package(Protobuf REQUIRED)

# 头文件
include_directories(
    ${Protobuf_INCLUDE_DIRS}
)

# zookeeper_mt 同步API需要
add_compile_definitions(THREADED)

# 全局链接库
set(LIBS
    ${Protobuf_LIBRARIES}
    pthread
    zookeeper_mt
    muduo_net
    muduo_base
    glog
    rt
)

# 添加子目录
add_subdirectory(src)
add_subdirectory(example)