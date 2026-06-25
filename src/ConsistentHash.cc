#include "ConsistentHash.h"
#include <iostream>

// ============================================================================
// CRC32 查找表（256 个 uint32_t，共 1KB）
// ============================================================================
// CRC32 是一种快速的非加密哈希算法，广泛用于网络传输校验和分布式哈希。
// 使用查表法（Lookup Table）而不是逐位计算，速度极快。
// 这个表是 CRC32 多项式 0xEDB88320（IEEE 802.3 标准）的预计算结果。
// 每个字节有 256 种可能值，所以表大小是 256。
//
static const uint32_t kCrc32Table[256] = {
    0x00000000, 0x77073096, 0xee0e612c, 0x990951ba, 0x076dc419, 0x706af48f,
    0xe963a535, 0x9e6495a3, 0x0edb8832, 0x79dcb8a4, 0xe0d5e91e, 0x97d2d988,
    0x09b64c2b, 0x7eb17cbd, 0xe7b82d07, 0x90bf1d91, 0x1db71064, 0x6ab020f2,
    0xf3b97148, 0x84be41de, 0x1adad47d, 0x6ddde4eb, 0xf4d4b551, 0x83d385c7,
    0x136c9856, 0x646ba8c0, 0xfd62f97a, 0x8a65c9ec, 0x14015c4f, 0x63066cd9,
    0xfa0f3d63, 0x8d080df5, 0x3b6e20c8, 0x4c69105e, 0xd56041e4, 0xa2677172,
    0x3c03e4d1, 0x4b04d447, 0xd20d85fd, 0xa50ab56b, 0x35b5a8fa, 0x42b2986c,
    0xdbbbc9d6, 0xacbcf940, 0x32d86ce3, 0x45df5c75, 0xdcd60dcf, 0xabd13d59,
    0x26d930ac, 0x51de003a, 0xc8d75180, 0xbfd06116, 0x21b4f4b5, 0x56b3c423,
    0xcfba9599, 0xb8bda50f, 0x2802b89e, 0x5f058808, 0xc60cd9b2, 0xb10be924,
    0x2f6f7c87, 0x58684c11, 0xc1611dab, 0xb6662d3d, 0x76dc4190, 0x01db7106,
    0x98d220bc, 0xefd5102a, 0x71b18589, 0x06b6b51f, 0x9fbfe4a5, 0xe8b8d433,
    0x7807c9a2, 0x0f00f934, 0x9609a88e, 0xe10e9818, 0x7f6a0dbb, 0x086d3d2d,
    0x91646c97, 0xe6635c01, 0x6b6b51f4, 0x1c6c6162, 0x856530d8, 0xf262004e,
    0x6c0695ed, 0x1b01a57b, 0x8208f4c1, 0xf50fc457, 0x65b0d9c6, 0x12b7e950,
    0x8bbeb8ea, 0xfcb9887c, 0x62dd1ddf, 0x15da2d49, 0x8cd37cf3, 0xfbd44c65,
    0x4db26158, 0x3ab551ce, 0xa3bc0074, 0xd4bb30e2, 0x4adfa541, 0x3dd895d7,
    0xa4d1c46d, 0xd3d6f4fb, 0x4369e96a, 0x346ed9fc, 0xad678846, 0xda60b8d0,
    0x44042d73, 0x33031de5, 0xaa0a4c5f, 0xdd0d7cc9, 0x5005713c, 0x270241aa,
    0xbe0b1010, 0xc90c2086, 0x5768b525, 0x206f85b3, 0xb966d409, 0xce61e49f,
    0x5edef90e, 0x29d9c998, 0xb0d09822, 0xc7d7a8b4, 0x59b33d17, 0x2eb40d81,
    0xb7bd5c3b, 0xc0ba6cad, 0xedb88320, 0x9abfb3b6, 0x03b6e20c, 0x74b1d29a,
    0xead54739, 0x9dd277af, 0x04db2615, 0x73dc1683, 0xe3630b12, 0x94643b84,
    0x0d6d6a3e, 0x7a6a5aa8, 0xe40ecf0b, 0x9309ff9d, 0x0a00ae27, 0x7d079eb1,
    0xf00f9344, 0x8708a3d2, 0x1e01f268, 0x6906c2fe, 0xf762575d, 0x806567cb,
    0x196c3671, 0x6e6b06e7, 0xfed41b76, 0x89d32be0, 0x10da7a5a, 0x67dd4acc,
    0xf9b9df6f, 0x8ebeeff9, 0x17b7be43, 0x60b08ed5, 0xd6d6a3e8, 0xa1d1937e,
    0x38d8c2c4, 0x4fdff252, 0xd1bb67f1, 0xa6bc5767, 0x3fb506dd, 0x48b2364b,
    0xd80d2bda, 0xaf0a1b4c, 0x36034af6, 0x41047a60, 0xdf60efc3, 0xa867df55,
    0x316e8eef, 0x4669be79, 0xcb61b38c, 0xbc66831a, 0x256fd2a0, 0x5268e236,
    0xcc0c7795, 0xbb0b4703, 0x220216b9, 0x5505262f, 0xc5ba3bbe, 0xb2bd0b28,
    0x2bb45a92, 0x5cb36a04, 0xc2d7ffa7, 0xb5d0cf31, 0x2cd99e8b, 0x5bdeae1d,
    0x9b64c2b0, 0xec63f226, 0x756aa39c, 0x026d930a, 0x9c0906a9, 0xeb0e363f,
    0x72076785, 0x05005713, 0x95bf4a82, 0xe2b87a14, 0x7bb12bae, 0x0cb61b38,
    0x92d28e9b, 0xe5d5be0d, 0x7cdcefb7, 0x0bdbdf21, 0x86d3d2d4, 0xf1d4e242,
    0x68ddb3f8, 0x1fda836e, 0x81be16cd, 0xf6b9265b, 0x6fb077e1, 0x18b74777,
    0x88085ae6, 0xff0f6a70, 0x66063bca, 0x11010b5c, 0x8f659eff, 0xf862ae69,
    0x616bffd3, 0x166ccf45, 0xa00ae278, 0xd70dd2ee, 0x4e048354, 0x3903b3c2,
    0xa7672661, 0xd06016f7, 0x4969474d, 0x3e6e77db, 0xaed16a4a, 0xd9d65adc,
    0x40df0b66, 0x37d83bf0, 0xa9bcae53, 0xdebb9ec5, 0x47b2cf7f, 0x30b5ffe9,
    0xbdbdf21c, 0xcabac28a, 0x53b39330, 0x24b4a3a6, 0xbad03605, 0xcdd70693,
    0x54de5729, 0x23d967bf, 0xb3667a2e, 0xc4614ab8, 0x5d681b02, 0x2a6f2b94,
    0xb40bbe37, 0xc30c8ea1, 0x5a05df1b, 0x2d02ef8d,
};

// ============================================================================
// hash_func — CRC32 哈希（查表法实现）
// ============================================================================
// 输入一个字符串（如 "127.0.0.1:8000#3"），输出一个 uint32_t 哈希值。
// CRC32 不是加密哈希（不防碰撞攻击），但用于负载均衡已经足够好，
// 且速度远快于 MD5/SHA256。
//
// 【算法简介】
//   1. 初始 crc = 0xFFFFFFFF
//   2. 遍历每个字节：crc = table[(crc ^ byte) & 0xFF] ^ (crc >> 8)
//   3. 最后返回 crc ^ 0xFFFFFFFF
//
uint32_t ConsistentHash::hash_func(const std::string &data) {
  uint32_t crc = 0xFFFFFFFF;
  for (size_t i = 0; i < data.length(); ++i) {
    crc =
        kCrc32Table[(crc ^ static_cast<uint8_t>(data[i])) & 0xFF] ^ (crc >> 8);
  }
  return crc ^ 0xFFFFFFFF;
}

// ============================================================================
// 构造函数：初始化配置，启动后台负载均衡线程
// ============================================================================
ConsistentHash::ConsistentHash(HashConfig cfg)
    : m_config(cfg), m_total_requests(0), m_stop_balancer(false) {
  start_balancer();  // 创建后台线程，每 2 秒检查负载分布
}

// ============================================================================
// 析构函数：安全停止后台线程
// ============================================================================
ConsistentHash::~ConsistentHash() {
  m_stop_balancer = true;           // 通知后台线程停止
  if (m_balancer_thread.joinable()) {
    m_balancer_thread.join();       // 等待后台线程退出
  }
}

// ============================================================================
// add_node_internal — 内部方法：添加节点及其虚拟节点到哈希环
// ============================================================================
//
// 【虚拟节点的实现方式】
//   真实节点 "127.0.0.1:8000"
//   虚拟节点 "127.0.0.1:8000#0", "127.0.0.1:8000#1", ..., "127.0.0.1:8000#9"
//   对每个虚拟节点计算 hash，插入 m_keys 和 m_ring
//   这样一个真实节点在环上有 replicas 个位置
//
// 【调用者需持有写锁】
//   此方法不加锁，调用者（AddNodes/UpdateNodes）传入写锁后调用
//
void ConsistentHash::add_node_internal(const std::string &node, int replicas) {
  for (int i = 0; i < replicas; ++i) {
    // 构造虚拟节点名：真实节点名 + "#" + 序号
    // 例如 "127.0.0.1:8000#3"
    std::string virtual_name = node + "#" + std::to_string(i);

    // 计算这个虚拟节点在哈希环上的位置
    uint32_t h = hash_func(virtual_name);

    // 插入环中
    m_keys.push_back(h);       // 哈希值数组（后面会排序）
    m_ring[h] = node;          // 哈希值 → 真实节点（多个哈希值映射到同一个真实节点）
  }

  // 记录这个节点的虚拟节点数量
  m_node_replicas[node] = replicas;

  // 初始化这个节点的请求计数器（如果还没有）
  if (m_node_counts.find(node) == m_node_counts.end()) {
    // 用 shared_ptr 包装 atomic，因为后续要在读锁外获取并更新
    m_node_counts[node] = std::make_shared<std::atomic<long long>>(0);
  }
}

// ============================================================================
// AddNodes — 批量添加节点
// ============================================================================
void ConsistentHash::AddNodes(const std::vector<std::string> &nodes) {
  // 写锁：修改哈希环期间不允许读取
  std::unique_lock<std::shared_timed_mutex> lock(m_rw_mtx);

  for (size_t i = 0; i < nodes.size(); ++i) {
    if (!nodes[i].empty()) {
      add_node_internal(nodes[i], m_config.replicas);  // 每个节点初始 replicas=10 个虚拟节点
    }
  }

  // 关键！插入后必须排序，否则 std::lower_bound 二分查找会出错
  std::sort(m_keys.begin(), m_keys.end());
}

// ============================================================================
// RemoveNode — 移除节点
// ============================================================================
void ConsistentHash::RemoveNode(const std::string &node) {
  std::unique_lock<std::shared_timed_mutex> lock(m_rw_mtx);  // 写锁

  // 检查这个节点是否存在
  auto it_rep = m_node_replicas.find(node);
  if (it_rep == m_node_replicas.end())
    return;  // 节点不存在，直接返回

  int replicas = it_rep->second;  // 这个节点有多少个虚拟节点

  // 删除所有虚拟节点
  for (int i = 0; i < replicas; ++i) {
    uint32_t h = hash_func(node + "#" + std::to_string(i));
    m_ring.erase(h);  // 从 ring 中删除

    // std::remove 不改变容器大小，把要删除的元素移到末尾，
    // 配合 erase 真正删除。这是 C++ 经典的 "erase-remove 惯用法"
    auto it_vec = std::remove(m_keys.begin(), m_keys.end(), h);
    m_keys.erase(it_vec, m_keys.end());
  }

  // 清理节点相关的元数据
  m_node_replicas.erase(node);   // 删除虚拟节点计数
  m_node_counts.erase(node);     // 删除请求计数器
}

// ============================================================================
// GetTargetNode — 核心方法：根据 key 选择一个目标节点
// ============================================================================
//
// 【算法流程】
//   1. 对 key 进行 CRC32 哈希，得到一个值 h（在 0 ~ 2^32-1 之间）
//   2. 在排序后的 m_keys 数组中用 lower_bound 二分查找：找到第一个 >= h 的位置
//   3. 如果 h 比所有 key 都大（返回 end()），就绕回到环的起点（取第一个）
//   4. 通过 m_ring 映射得到真实节点地址
//
// 【性能优化 — 采样而非每次计数】
//   100 个线程，每秒百万次请求，如果每次 GetTargetNode 都做一次 atomic fetch_add，
//   CPU 缓存一致性协议的开销会非常大。
//   解决方案：每个线程用 thread_local 变量累积 100 次查询后，批量上报一次。
//   这样 atomic 操作减少 100 倍，对统计精度影响微乎其微。
//
// 【读写锁优化】
//   哈希环的查找用 shared_lock（读锁），100 个线程可以同时进入查找。
//   只有修改环的时候（AddNodes/RemoveNode）才用 unique_lock（写锁）阻塞所有读。
//
std::string ConsistentHash::GetTargetNode(const std::string &key) {
  std::string node;
  std::shared_ptr<std::atomic<long long>> counter_ptr;

  {
    // ★ 关键优化：使用共享锁（读锁），允许所有查询线程并发进入
    std::shared_lock<std::shared_timed_mutex> lock(m_rw_mtx);

    if (m_keys.empty())
      return "";  // 环为空，没有可用节点

    // 计算请求 key 的哈希值
    uint32_t h = hash_func(key);

    // std::lower_bound：在排序数组中二分查找第一个 >= h 的位置
    // 时间复杂度 O(log N)，比遍历快得多
    auto it = std::lower_bound(m_keys.begin(), m_keys.end(), h);

    // 如果 h 大于环上所有虚拟节点的哈希值，就"绕回"到环的起点
    // 这就是"环形"的体现 — 首尾相连
    if (it == m_keys.end())
      it = m_keys.begin();

    // 查 m_ring 得到虚拟节点对应的真实节点地址
    node = m_ring[*it];

    // 获取该节点的原子计数器指针（用于后续统计）
    counter_ptr = m_node_counts[node];
  }  // 读锁在这里释放（离开作用域）

  // ----- 采样计数（在读锁之外进行） -----
  // thread_local 变量：每个线程独立一份，不需要加锁，不需要原子操作
  thread_local int sample_counter = 0;

  // 每 100 次查询才上报一次，把 atomic 操作减少 100 倍
  if (++sample_counter >= 100) {
    if (counter_ptr) {
      // atomic fetch_add：线程安全地累加 100
      // memory_order_relaxed：只要计数准确，不需要同步其他内存操作
      counter_ptr->fetch_add(100, std::memory_order_relaxed);
    }
    // 全局请求计数也累加 100
    m_total_requests.fetch_add(100, std::memory_order_relaxed);
    sample_counter = 0;  // 重置采样计数器
  }

  return node;  // 返回选中的节点地址
}

// ============================================================================
// start_balancer — 启动后台负载均衡线程
// ============================================================================
//
// 【设计思路】
//   创建一个后台线程，每隔 2 秒自动检测负载分布。
//   如果发现某些节点负载过高（超过 balance_threshold 阈值），
//   自动调整各节点的虚拟节点数量来均衡负载。
//
void ConsistentHash::start_balancer() {
  m_balancer_thread = std::thread([this]() {
    // lambda 捕获 this，在线程中可以访问成员变量
    while (!m_stop_balancer) {               // 检查停止信号
      std::this_thread::sleep_for(std::chrono::seconds(2));  // 睡眠 2 秒
      if (!m_stop_balancer)                  // 再次检查（可能在睡眠期间被通知停止）
        check_and_rebalance();               // 检查负载并可能执行 rebalance
    }
  });
}

// ============================================================================
// check_and_rebalance — 检查负载是否均衡，决定是否触发 rebalance
// ============================================================================
void ConsistentHash::check_and_rebalance() {
  // 请求量太少时不检查（统计数据没有意义）
  if (m_total_requests.load() < 500)
    return;

  std::unique_lock<std::shared_timed_mutex> lock(m_rw_mtx);  // 独占锁

  if (m_node_replicas.empty())
    return;

  // 计算平均每个节点的请求量
  double avg =
      static_cast<double>(m_total_requests.load()) / m_node_replicas.size();

  double max_skew = 0.0;  // 最大偏差比例

  // 遍历每个节点，计算它偏离平均值的比例
  for (auto const &pair : m_node_counts) {
    // skew = |实际请求数 - 平均值| / 平均值
    // 例如 平均 1000，实际 1500 → skew = 500/1000 = 0.5（偏差 50%）
    double skew = std::abs(static_cast<double>(pair.second->load()) - avg) /
                  (avg > 0 ? avg : 1.0);
    if (skew > max_skew)
      max_skew = skew;  // 记录最大偏差
  }

  // 如果最大偏差超过配置的阈值（默认 0.25 = 25%），触发 rebalance
  if (max_skew > m_config.balance_threshold) {
    rebalance_logic();
  }
}

// ============================================================================
// rebalance_logic — 自适应调整虚拟节点数量
// ============================================================================
//
// 【核心算法】
//   假设平均负载为 avg，节点 N 的负载为 count：
//
//   如果 ratio > 1（负载偏高）：
//     new_rep = old_rep / ratio     → 减少虚拟节点，让它"命中"更少
//
//   如果 ratio < 1（负载偏低）：
//     new_rep = old_rep * (2 - ratio) → 增加虚拟节点，让它"命中"更多
//     （为什么是 2-ratio？当 ratio=0.5 时，2-0.5=1.5，增加 50% 的虚拟节点
//       这是一个经验公式，相比直接用 1/ratio 更保守，避免某节点突然暴涨）
//
//   新虚拟节点数被限制在 [min_replicas, max_replicas] 范围内。
//
//   然后清空计数器，让下一轮统计基于新的环结构重新开始。
//
void ConsistentHash::rebalance_logic() {

  // 计算平均负载
  double avg =
      static_cast<double>(m_total_requests.load()) / m_node_replicas.size();

  // 保存旧的虚拟节点配置（用来删除旧节点）
  auto old_replicas_map = m_node_replicas;

  // 保存计数器快照并清空
  auto counts_snapshot = m_node_counts;
  m_node_counts.clear();           // 清空旧计数器
  m_total_requests.store(0);       // 重置全局计数

  for (auto const &pair : counts_snapshot) {
    const std::string &node = pair.first;
    long long count = pair.second->load();
    int old_rep = old_replicas_map[node];

    // 计算负载比例
    double ratio = (avg > 0) ? (static_cast<double>(count) / avg) : 1.0;

    int new_rep;

    if (ratio > 1.0) {
      // 负载偏高 → 减少虚拟节点
      // 例如 ratio=1.5，old_rep=10 → new_rep = round(10/1.5) = 7
      new_rep = static_cast<int>(std::round(old_rep / ratio));
    } else {
      // 负载偏低 → 增加虚拟节点
      // 例如 ratio=0.5，old_rep=10 → new_rep = round(10 * (2.0-0.5)) = 15
      new_rep = static_cast<int>(std::round(old_rep * (2.0 - ratio)));
    }

    // clamp：限制在 [min_replicas, max_replicas] 范围内
    // 防止某个节点被缩到 0（被"饿死"），或者膨胀到占据整个环
    new_rep = std::max(m_config.min_replicas,
                       std::min(m_config.max_replicas, new_rep));

    // 只有虚拟节点数确实变了，才重建
    if (new_rep != old_rep) {
      // 第一步：删除旧的虚拟节点
      for (int i = 0; i < old_rep; ++i) {
        uint32_t h = hash_func(node + "#" + std::to_string(i));
        m_ring.erase(h);
        auto it_v = std::remove(m_keys.begin(), m_keys.end(), h);
        m_keys.erase(it_v, m_keys.end());
      }
      // 第二步：添加新的虚拟节点（数量为 new_rep）
      add_node_internal(node, new_rep);
    }
  }

  // 重新排序（因为增删了虚拟节点）
  std::sort(m_keys.begin(), m_keys.end());
}

// ============================================================================
// GetStats — 获取负载统计信息（用于监控和调试）
// ============================================================================
// 返回每个节点处理的请求比例
// 例如 {"127.0.0.1:8000": 0.33, "127.0.0.1:8001": 0.67}
//
std::unordered_map<std::string, double> ConsistentHash::GetStats() {
  std::shared_lock<std::shared_timed_mutex> lock(m_rw_mtx);  // 读锁（不修改数据）
  std::unordered_map<std::string, double> stats;

  long long total = m_total_requests.load();
  if (total == 0)
    return stats;  // 没有请求，返回空 map

  for (auto const &pair : m_node_counts) {
    // 计算每个节点的请求百分比
    stats[pair.first] = static_cast<double>(pair.second->load()) / total;
  }
  return stats;
}

// ============================================================================
// UpdateNodes — 全量更新节点列表（ZooKeeper 检测到变化时调用）
// ============================================================================
//
// 【使用场景】
//   当 ZK Watcher 检测到服务节点上线/下线时，调用此方法全量重建哈希环。
//   为什么是全量更新而不是增量更新？
//     - ZK 返回的是"当前所有子节点"，不告诉你具体是哪个增了还是减了
//     - 全量重建更简单可靠，避免增量更新的边界情况
//     - 哈希环的节点数通常不多（几到几十个），全量重建代价很小
//
void ConsistentHash::UpdateNodes(const std::vector<std::string> &nodes) {
  // 1. 加写锁，确保修改期间没有人能读取环
  std::unique_lock<std::shared_timed_mutex> lock(m_rw_mtx);

  // 2. 清空旧数据（哈希重建，从头开始）
  m_keys.clear();
  m_ring.clear();
  m_node_replicas.clear();

  // 重要：全量更新时，旧的统计数据已经没有意义了，必须清空
  m_node_counts.clear();
  m_total_requests.store(0);

  // 3. 重新添加所有节点
  for (size_t i = 0; i < nodes.size(); ++i) {
    if (!nodes[i].empty()) {
      add_node_internal(nodes[i], m_config.replicas);  // 使用初始虚拟节点数
    }
  }

  // 4. 重新排序，恢复哈希环
  std::sort(m_keys.begin(), m_keys.end());

  std::cout << "[ConsistentHash] 节点列表已全量更新，共计 " << nodes.size()
            << " 个节点。" << std::endl;
}
