#include "Krpcconfig.h"
#include "memory"

// ============================================================================
// LoadConfigFile — 加载并解析配置文件
// ============================================================================
//
// 【执行流程】
//   1. 用 fopen 打开配置文件
//   2. 逐行 fgets 读取
//   3. 对每一行：去掉首尾空格 → 跳过注释/空行 → 按 = 分割 → 得到 key 和 value
//   4. 存入 config_map（unordered_map）
//
// 【为什么用 unique_ptr 管理 FILE*？】
//   unique_ptr<FILE, decltype(&fclose)> 是 RAII 的典型应用：
//     - 构造时获取资源（打开文件）
//     - 析构时自动释放资源（fclose），即使中途 return 或异常也不会泄露
//   不用手动写 fclose，避免忘记关闭文件导致资源泄露。
//
void Krpcconfig::LoadConfigFile(const char *config_file) {
    // unique_ptr 自定义删除器：第二个模板参数是删除器类型，第二个构造函数参数是删除器函数
    // 当 pf 离开作用域时，自动调用 fclose 关闭文件
    std::unique_ptr<FILE, decltype(&fclose)> pf(
        fopen(config_file, "r"),  // 以只读模式打开配置文件
        &fclose                    // 指定删除器为 fclose 函数
    );

    if (pf == nullptr) {  // 文件打开失败（文件不存在、权限不足等）
        exit(EXIT_FAILURE);  // 直接终止程序，因为没有配置无法正常运行
    }

    char buf[1024];  // 每行读取缓冲区（1024 字节足够存放一行配置）

    // fgets：从文件读一行，遇到换行符或缓冲区满时停止
    // 返回值：成功返回 buf 指针，读到文件末尾/出错返回 nullptr
    // pf.get()：从 unique_ptr 获取原始 FILE* 指针
    while (fgets(buf, 1024, pf.get()) != nullptr) {
        std::string read_buf(buf);  // C 字符串 → C++ string，方便操作
        Trim(read_buf);             // 去掉首尾空格

        // 跳过注释行（#开头）和空行
        if (read_buf[0] == '#' || read_buf.empty()) continue;

        // 查找等号分隔符
        int index = read_buf.find('=');
        if (index == -1) continue;  // 找不到等号，跳过该行（格式错误）

        // 提取 key（等号左边）
        std::string key = read_buf.substr(0, index);  // 从位置0截取到等号前
        Trim(key);  // 去掉可能存在的空格，如 " key " → "key"

        // 提取 value（等号右边）
        // 查找行尾换行符的位置（fgets 会把 \n 也读进来）
        int endindex = read_buf.find('\n', index);
        // substr(index+1, endindex-index-1)：从等号后一个字符开始，截取到换行符前
        std::string value = read_buf.substr(index + 1, endindex - index - 1);
        Trim(value);  // 去掉可能存在的空格

        // 存入配置 map
        // insert 如果 key 已存在，不会覆盖（保留第一次的值）
        config_map.insert({key, value});
    }
    // 函数结束时 unique_ptr 自动调用 fclose(pf)，不需要手动关闭
}

// ============================================================================
// Load — 查询配置项
// ============================================================================
std::string Krpcconfig::Load(const std::string &key) {
    auto it = config_map.find(key);  // 在 unordered_map 中 O(1) 查找
    if (it == config_map.end()) {    // 没有找到这个 key
        return "";                    // 返回空字符串，调用者自行判断
    }
    return it->second;               // 返回对应的 value
}

// ============================================================================
// Trim — 去掉字符串首尾的空格（原地修改）
// ============================================================================
//
// 【实现思路】
//   1. find_first_not_of(' ') 找到第一个非空格字符的位置
//      → 从这个位置截取到末尾，就去掉了前面空格
//   2. find_last_not_of(' ') 找到最后一个非空格字符的位置
//      → 从开头截取到这个位置，就去掉了后面空格
//
//   例如："  hello world  " → 先去前空格 → "hello world  " → 再去后空格 → "hello world"
//
void Krpcconfig::Trim(std::string &read_buf) {
    // ----- 去前面空格 -----
    int index = read_buf.find_first_not_of(' ');
    if (index != -1) {  // 找到了非空格字符（如果全是空格，index=-1，不处理）
        // 从 index 截取到末尾
        read_buf = read_buf.substr(index, read_buf.size() - index);
    }

    // ----- 去后面空格 -----
    index = read_buf.find_last_not_of(' ');
    if (index != -1) {  // 找到了非空格字符
        // 从开头截取到 index（包含 index 位置的字符，所以 +1）
        read_buf = read_buf.substr(0, index + 1);
    }
}
