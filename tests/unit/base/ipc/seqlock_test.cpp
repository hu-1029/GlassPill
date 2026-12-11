#include <gp/base/ipc/seqlock.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>
#include <type_traits>
#include <vector>

namespace
{

using gp::base::ipc::SeqLock;

struct MultiFieldRecord
{
    uint64_t epoch;
    uint64_t fieldA;
    uint64_t fieldB;
    uint64_t fieldC;
    uint64_t xorChecksum;
    uint64_t sumChecksum;
};

static_assert(std::is_trivially_copyable_v<SeqLock<MultiFieldRecord>>,
              "SeqLock<T> 必须满足 trivially copyable 以便直接放入 SharedSection。");
static_assert(std::is_standard_layout_v<SeqLock<MultiFieldRecord>>, "SeqLock<T> 应保持标准布局。");

MultiFieldRecord MakeConsistentRecord(uint64_t epoch) noexcept
{
    MultiFieldRecord rec = {};
    rec.epoch = epoch;
    rec.fieldA = epoch * 0x9E3779B97F4A7C15ULL + 0x123456789ABCDEF0ULL;
    rec.fieldB = (~rec.fieldA) ^ (epoch << 17U);
    rec.fieldC = (rec.fieldA + rec.fieldB) ^ 0xA5A5A5A55A5A5A5AULL;
    rec.xorChecksum = rec.epoch ^ rec.fieldA ^ rec.fieldB ^ rec.fieldC;
    rec.sumChecksum = rec.epoch + rec.fieldA + rec.fieldB + rec.fieldC;
    return rec;
}

bool IsRecordConsistent(const MultiFieldRecord& rec) noexcept
{
    const MultiFieldRecord expected = MakeConsistentRecord(rec.epoch);
    return rec.fieldA == expected.fieldA && rec.fieldB == expected.fieldB && rec.fieldC == expected.fieldC &&
           rec.xorChecksum == expected.xorChecksum && rec.sumChecksum == expected.sumChecksum;
}

TEST(SeqLockTest, BasicWriteReadAndFallbackWhenStuckOdd)
{
    SeqLock<MultiFieldRecord> lock(MakeConsistentRecord(1ULL));
    EXPECT_EQ(lock.Sequence(), 0ULL);

    MultiFieldRecord out = {};
    ASSERT_TRUE(lock.TryRead(out));
    EXPECT_EQ(out.epoch, 1ULL);
    EXPECT_TRUE(IsRecordConsistent(out));

    lock.Write(MakeConsistentRecord(2ULL));
    EXPECT_EQ(lock.Sequence(), 2ULL);

    bool consistent = false;
    const MultiFieldRecord readVal = lock.Read(&consistent);
    EXPECT_TRUE(consistent);
    EXPECT_EQ(readVal.epoch, 2ULL);
    EXPECT_TRUE(IsRecordConsistent(readVal));

    // 模拟写者进程在奇数序列号状态崩溃：Read() 自旋 1000 次后应安全退出并记 false，且返回最后一次数据
    const uint64_t stuckOddSeq = 3ULL;
    std::memcpy(&lock, &stuckOddSeq, sizeof(stuckOddSeq));

    MultiFieldRecord untouched = MakeConsistentRecord(99ULL);
    EXPECT_FALSE(lock.TryRead(untouched));
    EXPECT_EQ(untouched.epoch, 99ULL);

    bool fallbackOk = true;
    const MultiFieldRecord fallbackVal = lock.Read(fallbackOk);
    EXPECT_FALSE(fallbackOk);
    EXPECT_EQ(fallbackVal.epoch, 2ULL);
}

TEST(SeqLockTest, OneWriterFourReadersTwoSecondsStressAlwaysConsistent)
{
    SeqLock<MultiFieldRecord> sharedLock(MakeConsistentRecord(0ULL));

    std::atomic<bool> stopFlag{false};
    std::atomic<uint64_t> mismatchCount{0ULL};
    std::atomic<uint64_t> totalConsistentReads{0ULL};
    std::atomic<uint64_t> totalWrites{0ULL};

    std::thread writer([&]() noexcept {
        uint64_t nextEpoch = 1ULL;
        while (!stopFlag.load(std::memory_order_relaxed))
        {
            sharedLock.Write(MakeConsistentRecord(nextEpoch));
            ++nextEpoch;
        }
        totalWrites.store(nextEpoch - 1ULL, std::memory_order_relaxed);
    });

    constexpr size_t kReaderCount = 4U;
    std::vector<std::thread> readers;
    readers.reserve(kReaderCount);

    for (size_t idx = 0U; idx < kReaderCount; ++idx)
    {
        readers.emplace_back([&, idx]() noexcept {
            uint64_t localReads = 0ULL;
            MultiFieldRecord tryOut = {};

            while (!stopFlag.load(std::memory_order_relaxed))
            {
                if ((idx & 1U) == 0U)
                {
                    if (sharedLock.TryRead(tryOut))
                    {
                        ++localReads;
                        if (!IsRecordConsistent(tryOut))
                        {
                            mismatchCount.fetch_add(1ULL, std::memory_order_relaxed);
                        }
                    }
                }
                else
                {
                    bool ok = false;
                    const MultiFieldRecord snap = sharedLock.Read(&ok);
                    if (ok)
                    {
                        ++localReads;
                        if (!IsRecordConsistent(snap))
                        {
                            mismatchCount.fetch_add(1ULL, std::memory_order_relaxed);
                        }
                    }
                }
            }
            totalConsistentReads.fetch_add(localReads, std::memory_order_relaxed);
        });
    }

    std::this_thread::sleep_for(std::chrono::seconds(2));
    stopFlag.store(true, std::memory_order_relaxed);

    writer.join();
    for (auto& reader : readers)
    {
        reader.join();
    }

    EXPECT_EQ(mismatchCount.load(), 0ULL);
    EXPECT_GT(totalWrites.load(), 0ULL);
    EXPECT_GT(totalConsistentReads.load(), 0ULL);
}

} // namespace
