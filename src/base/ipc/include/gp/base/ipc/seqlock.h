#pragma once

// 单写者多读者无锁顺序锁（SeqLock）：兼容 x64 与 ARM64 弱内存序，满足 trivially copyable 可直接置于共享内存中。

#include <gp/base/core/win32.h>

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace gp::base::ipc
{

// 当 T 的对齐要求超过 8 字节时，alignas 会引入预期的结构体尾部填充，局部屏蔽 C4324 警告
#pragma warning(push)
#pragma warning(disable : 4324)

/// 单写者多读者无锁顺序锁（SeqLock）。
/// 内存布局仅包含 64 位序列计数与对齐的 T 字数组，自身满足 trivially copyable 与 standard-layout，
/// 可直接作为 SharedSection<U> 的成员或顶层负载跨进程共享。
///
/// ARM64 弱内存序同步保证：
/// - 写者：将序列号置为奇数 → acq_rel 线程屏障（ARM64 DMB ISH）阻止后续数据写被重排到奇数标记之前 →
///   逐字 relaxed 原子写避免 C++ 数据竞争 UB → release 存储偶数序列号（ARM64 STLR）发布新快照。
/// - 读者：acquire 读取序列号（ARM64 LDAR）确认偶数 → 逐字 relaxed 原子读采样 →
///   acquire 线程屏障（ARM64 DMB ISHLD/ISH）阻止数据读被重排到第二次序列号校验之后 → 校验序列号未变。
template <class T> class SeqLock
{
    static_assert(!std::is_const_v<T>, "SeqLock<T> 的值类型 T 不能带有 const 限定。");
    static_assert(std::is_trivially_copyable_v<T>, "SeqLock<T> 要求 T 必须为 trivially copyable 类型。");
    static_assert(std::atomic_ref<uint64_t>::is_always_lock_free, "SeqLock<T> 要求 64 位原子引用始终无锁。");

  public:
    /// Read() 自旋重试的最大次数上限，防止写者在临界区内崩溃导致读者永久死循环。
    static constexpr uint32_t kMaxReadRetries = 1000U;

    /// 默认构造：序列号置 0（偶数），内部数据区清零；永不失败。
    constexpr SeqLock() noexcept = default;

    /// 以给定的初始值构造 SeqLock（序列号为 0）；永不失败。
    explicit SeqLock(const T& initialValue) noexcept
    {
        std::memcpy(m_words, &initialValue, sizeof(T));
    }

    SeqLock(const SeqLock&) noexcept = default;
    SeqLock& operator=(const SeqLock&) noexcept = default;
    SeqLock(SeqLock&&) noexcept = default;
    SeqLock& operator=(SeqLock&&) noexcept = default;
    ~SeqLock() noexcept = default;

    /// 单写者写入新快照（注意：多写者并发写入须由调用方在外部加锁串行化）。
    /// 失败行为：无锁纯内存操作，永不失败、永不抛异常。
    void Write(const T& value) noexcept
    {
        uint64_t localWords[kWordCount] = {};
        std::memcpy(localWords, &value, sizeof(T));

        std::atomic_ref<uint64_t> seq(m_seq);
        const uint64_t currentSeq = seq.load(std::memory_order_relaxed);

        // 置为奇数标记写入开始；紧随 acq_rel 屏障确保在 ARM64 下所有数据字写入均排在奇数标记全局可见之后
        seq.store(currentSeq + 1U, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acq_rel);

        for (size_t i = 0; i < kWordCount; ++i)
        {
            std::atomic_ref<uint64_t>(m_words[i]).store(localWords[i], std::memory_order_relaxed);
        }

        // 以 release 语义递增为偶数，将全部数据字修改向后续 acquire 读者发布
        seq.store(currentSeq + 2U, std::memory_order_release);
    }

    /// 尝试执行一次无阻塞快照读取。
    /// 失败行为：若正处于写入过程或读取期间发生并发写入，返回 false 且不修改 out；成功返回 true；永不抛异常。
    [[nodiscard]] bool TryRead(T& out) const noexcept
    {
        uint64_t localWords[kWordCount];
        if (!TryReadWords(localWords))
        {
            return false;
        }
        std::memcpy(&out, localWords, sizeof(T));
        return true;
    }

    /// 自旋重试读取一致快照（最多重试 kMaxReadRetries = 1000 次）。
    /// 若在上限内读到自洽快照，将 *consistent（若非空）置为 true 并返回该快照；
    /// 若超过 1000 次仍遇到写冲突（如写者异常终止在奇数态），将 *consistent（若非空）记为 false 并返回最后一次采样值。
    /// 永不抛异常、绝不无限阻塞。
    [[nodiscard]] T Read(bool* consistent = nullptr) const noexcept
    {
        struct ByteBuffer
        {
            unsigned char bytes[sizeof(T)];
        };

        uint64_t localWords[kWordCount];
        for (uint32_t attempt = 0; attempt < kMaxReadRetries; ++attempt)
        {
            if (TryReadWords(localWords))
            {
                if (consistent != nullptr)
                {
                    *consistent = true;
                }
                ByteBuffer snapshot = {};
                std::memcpy(snapshot.bytes, localWords, sizeof(T));
                return std::bit_cast<T>(snapshot);
            }
            YieldProcessor();
        }

        for (size_t i = 0; i < kWordCount; ++i)
        {
            localWords[i] = std::atomic_ref<uint64_t>(m_words[i]).load(std::memory_order_relaxed);
        }
        std::atomic_thread_fence(std::memory_order_acquire);

        if (consistent != nullptr)
        {
            *consistent = false;
        }
        ByteBuffer fallback = {};
        std::memcpy(fallback.bytes, localWords, sizeof(T));
        return std::bit_cast<T>(fallback);
    }

    /// 引用重载版本：自旋读取一致快照，通过 consistent 引用输出本次读取是否一致（超过 1000 次重试记为 false）。
    [[nodiscard]] T Read(bool& consistent) const noexcept
    {
        return Read(&consistent);
    }

    /// 读取当前序列号（偶数表示空闲，奇数表示写者正在更新）；仅供诊断与测试使用，永不失败。
    [[nodiscard]] uint64_t Sequence() const noexcept
    {
        return std::atomic_ref<uint64_t>(m_seq).load(std::memory_order_acquire);
    }

  private:
    static constexpr size_t kStorageAlign = alignof(T) > alignof(uint64_t) ? alignof(T) : alignof(uint64_t);
    static constexpr size_t kWordCount = (sizeof(T) + sizeof(uint64_t) - 1U) / sizeof(uint64_t);

    [[nodiscard]] bool TryReadWords(uint64_t (&outWords)[kWordCount]) const noexcept
    {
        std::atomic_ref<uint64_t> seq(m_seq);
        const uint64_t seq1 = seq.load(std::memory_order_acquire);
        if ((seq1 & 1U) != 0U)
        {
            return false;
        }

        for (size_t i = 0; i < kWordCount; ++i)
        {
            outWords[i] = std::atomic_ref<uint64_t>(m_words[i]).load(std::memory_order_relaxed);
        }

        // 关键屏障：防止 ARM64 处理器或编译器将上方对 m_words 的读取重排到下方 seq2 读取之后
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint64_t seq2 = seq.load(std::memory_order_relaxed);
        return seq1 == seq2;
    }

    alignas(std::atomic_ref<uint64_t>::required_alignment) mutable uint64_t m_seq = 0U;
    alignas(kStorageAlign) mutable uint64_t m_words[kWordCount] = {};
};

#pragma warning(pop)

} // namespace gp::base::ipc
