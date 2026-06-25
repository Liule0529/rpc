#ifndef LOCK_FREE_QUEUE_H
#define LOCK_FREE_QUEUE_H

#include <atomic>
#include <vector>
#include <stdexcept>

// ============================================================================
// MPMCQueue — 无锁多生产者多消费者队列（MPMC = Multi-Producer Multi-Consumer）
// ============================================================================
//
// 【为什么需要无锁队列？】
//   传统队列用 std::mutex 保护，同一时刻只有一个线程能操作队列。
//   在高并发场景下（比如本项目的连接池），大量线程争抢一把锁会导致：
//     - 线程频繁阻塞/唤醒，上下文切换开销巨大
//     - CPU 时间浪费在等锁上，而不是干活
//   无锁队列通过 CPU 提供的原子指令（CAS）直接操作，线程不会阻塞，
//   真正实现了"有多少核就干多少活"。
//
// 【应用场景（本项目）】
//   连接池（KrpcConnectPool）用这个队列存储"空闲的 socket 文件描述符"。
//   100 个线程同时发 RPC 请求时，都要从这里借/还 fd，用无锁队列保证高性能。
//
// 【算法原理 — 基于序列号的环形缓冲区】
//   想象一个圆形跑道，每个格子有一个"轮次号"（sequence）：
//
//   初始状态（capacity=4，即 mask=3）：
//     格子索引:   0      1      2      3
//     序列号:     0      1      2      3      ← 初始化为索引值
//
//   生产者入队（push）第 0 个元素：
//     1. 看 enqueue_pos_ = 0，定位到 buffer_[0]
//     2. 检查 buffer_[0].sequence == 0（等于 pos，说明这个格子"空的，可以写"）
//     3. CAS 抢占 enqueue_pos_: 0→1（原子操作，只有一个线程能抢到）
//     4. 写入数据后，把 sequence 改成 pos+1 = 1（告诉消费者"有货了"）
//
//   消费者出队（pop）第 0 个元素：
//     1. 看 dequeue_pos_ = 0，定位到 buffer_[0]
//     2. 检查 buffer_[0].sequence == pos+1 = 1（等于 pos+1，说明"有数据，可以读"）
//     3. CAS 抢占 dequeue_pos_: 0→1
//     4. 读取数据后，把 sequence 改成 pos+mask+1 = 0+3+1 = 4
//        （为什么要加 mask+1？因为环形缓冲区循环使用，下一轮这个格子轮到第 4 号）
//
//   运行几轮后的状态：
//     格子索引:   0      1      2      3
//     序列号:     4      5      6      3      ← 0,1,2 被写过一轮，3 还没被写过
//     生产者下次写 buffer_[3]，因为 sequence(3)==pos(3)，这个格子是空的
//
template <typename T>
class MPMCQueue {
public:
    // 【构造函数】
    // capacity 必须是 2 的幂次方（如 2, 4, 8, 16, 32, ..., 1024）
    // 为什么？因为取模运算 `pos % capacity` 可以用位运算 `pos & (capacity-1)` 代替
    // 位运算比除法快几十倍，在热点路径上非常重要
    explicit MPMCQueue(size_t capacity)
        : capacity_(capacity), mask_(capacity - 1), buffer_(capacity) {
        // 用位运算技巧检测 capacity 是否是 2 的幂次方
        // 例如 capacity=8(1000), mask=7(0111), 8&7=0 ✓
        //      capacity=6(0110), mask=5(0101), 6&5=4 ✗（不是0，说明不是2的幂）
        if ((capacity & mask_) != 0) {
            throw std::invalid_argument("Capacity must be a power of 2");
        }
        // 初始化每个格子的序列号为它的索引值
        // sequence[i] = i，表示"第 i 轮可以写入这个格子"
        // 使用 relaxed 即可，因为此时还是单线程（构造函数中）
        for (size_t i = 0; i < capacity_; ++i) {
            buffer_[i].sequence.store(i, std::memory_order_relaxed);
        }
        enqueue_pos_.store(0, std::memory_order_relaxed);
        dequeue_pos_.store(0, std::memory_order_relaxed);
    }

    // ========================================================================
    // push — 入队操作（生产者线程调用）
    // 返回值：true = 入队成功，false = 队列已满
    // ========================================================================
    bool push(T const& data) {
        Cell* cell;
        // 【步骤1】读取当前队尾位置（多个生产者看到同一个 pos，下面用 CAS 竞争）
        size_t pos = enqueue_pos_.load(std::memory_order_relaxed);
        for (;;) {  // 无限循环，直到成功入队或发现队列已满
            // 【步骤2】定位到环形缓冲区中的格子
            // pos & mask_ 等价于 pos % capacity_，但速度快很多
            cell = &buffer_[pos & mask_];

            // 【步骤3】读取这个格子的"轮次号"
            // 用 acquire 语义：保证读到的 sequence 之后的所有读写不会被重排到前面
            size_t seq = cell->sequence.load(std::memory_order_acquire);

            // 【步骤4】判断格子状态
            // diff = seq - pos，有三种情况：
            intptr_t diff = (intptr_t)seq - (intptr_t)pos;

            if (diff == 0) {
                // 情况A：seq == pos → 这个格子是"空的"，可以写入
                // 尝试用 CAS 原子地把 enqueue_pos_ 从 pos 改成 pos+1
                // compare_exchange_weak：如果 enqueue_pos_==pos，就改成 pos+1 并返回 true
                //                       如果 enqueue_pos_!=pos（被其他线程抢了），改成 false
                // 只有抢到位置的线程才能 break，其他线程重新循环读新的 pos
                if (enqueue_pos_.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed))
                    break;  // 抢占成功！退出循环，准备写数据
            } else if (diff < 0) {
                // 情况B：seq < pos → 队列满了
                // 每个格子都有"轮次号"，当 seq 落后于 pos 时，
                // 说明生产者已经绕了一圈追上消费者了，没有空位
                return false;
            } else {
                // 情况C：seq > pos → 我读到的 pos 过期了
                // 其他线程已经推进了 enqueue_pos_，重新读最新的
                pos = enqueue_pos_.load(std::memory_order_relaxed);
            }
        }

        // 【步骤5】写入数据（此时只有我这个线程能写这个格子，安全）
        cell->data = data;

        // 【步骤6】更新序列号，通知消费者"有数据可读了"
        // 把 sequence 改成 pos+1，消费者检测到 seq == dequeue_pos+1 就知道可以消费
        // 用 release 语义：保证前面的 data 写入对后续的消费者可见
        cell->sequence.store(pos + 1, std::memory_order_release);
        return true;
    }

    // ========================================================================
    // pop — 出队操作（消费者线程调用）
    // 返回值：true = 出队成功，false = 队列为空
    // ========================================================================
    bool pop(T& data) {
        Cell* cell;
        // 【步骤1】读取当前队头位置
        size_t pos = dequeue_pos_.load(std::memory_order_relaxed);
        for (;;) {
            // 【步骤2】定位到环形缓冲区中的格子
            cell = &buffer_[pos & mask_];

            // 【步骤3】读取这个格子的"轮次号"
            size_t seq = cell->sequence.load(std::memory_order_acquire);

            // 【步骤4】判断格子状态
            // 注意：消费者检查的是 seq == pos + 1（有数据），而不是 seq == pos
            // 因为生产者写完数据后把 sequence 设成了 pos+1
            intptr_t diff = (intptr_t)seq - (intptr_t)(pos + 1);

            if (diff == 0) {
                // 情况A：seq == pos+1 → 这个格子有数据，可以消费
                // CAS 抢占 dequeue_pos_（和 push 对称）
                if (dequeue_pos_.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed))
                    break;
            } else if (diff < 0) {
                // 情况B：seq < pos+1 → 队列为空
                // 生产者还没写到这个位置
                return false;
            } else {
                // 情况C：seq > pos+1 → pos 过期了，重新读
                pos = dequeue_pos_.load(std::memory_order_relaxed);
            }
        }

        // 【步骤5】读取数据
        data = cell->data;

        // 【步骤6】更新序列号，"释放"这个格子
        // 为什么是 pos + mask_ + 1？
        // mask_+1 = capacity_，加上去表示"下一轮"的轮次号
        // 例如 capacity=4, pos=0：设置 sequence = 0+3+1 = 4
        // 当生产者下一轮绕回来（pos=4），看到 sequence==4，就知道这个格子又空了
        cell->sequence.store(pos + mask_ + 1, std::memory_order_release);
        return true;
    }

private:
    // 【每个缓冲区的格子】
    struct Cell {
        std::atomic<size_t> sequence;  // 轮次号：核心！通过它判断格子是空还是有数据
        T data;                         // 实际存储的数据
    };

    // 环形缓冲区
    const size_t capacity_;            // 容量（2的幂次方）
    const size_t mask_;                // 位掩码 = capacity_ - 1，用于快速取模
    std::vector<Cell> buffer_;         // 缓冲区数组

    // ========================================================================
    // alignas(64) — 缓存行对齐（Critical Performance！）
    // ========================================================================
    //
    // 【什么是缓存行（Cache Line）？】
    //   CPU 从内存读数据不是按字节读的，而是按"块"读的，一块 = 64 字节（x86架构）
    //   这个 64 字节的块就叫"缓存行"。
    //
    // 【什么是伪共享（False Sharing）？】
    //   假设 enqueue_pos_ 和 dequeue_pos_ 在同一个缓存行内（相距 < 64 字节）：
    //
    //     缓存行: [ enqueue_pos_ | dequeue_pos_ | ... ]
    //                ↑ 8字节         ↑ 8字节
    //             两者在同一个 64 字节块里！
    //
    //   生产者线程在 CPU 核心0 修改 enqueue_pos_ → 核心0 的缓存行被标记为"脏"
    //   消费者线程在 CPU 核心1 读取 dequeue_pos_ → 缓存一致性协议强制核心1
    //     重新从内存加载整个缓存行（虽然 dequeue_pos_ 没变！）
    //
    //   后果：enqueue 和 dequeue 本来毫无关系，却互相让对方缓存失效
    //        每次操作都触发缓存同步，性能断崖式下跌（可能慢 10-100 倍）
    //
    // 【解决方案】
    //   alignas(64) 强制每个变量独占一个缓存行。
    //   虽然浪费了 64-8=56 字节，但换来了：
    //     生产者改 enqueue_pos_ → 只影响自己的缓存行，消费者不受影响
    //     消费者改 dequeue_pos_ → 只影响自己的缓存行，生产者不受影响
    //   在高并发场景下，这点内存代价完全值得。
    //
    alignas(64) std::atomic<size_t> enqueue_pos_;   // 队尾指针（只有生产者写）
    alignas(64) std::atomic<size_t> dequeue_pos_;   // 队头指针（只有消费者写）
};

#endif
