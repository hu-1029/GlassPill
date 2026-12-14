#include <gp/engine/runtime/coalescer.h>

#include <gtest/gtest.h>

#include <chrono>
#include <semaphore>

namespace
{
using gp::engine::runtime::Coalescer;
using gp::engine::runtime::EngineThread;
using namespace std::chrono_literals;

TEST(CoalescerTest, TwentyTriggersInOneWindowRunOnceOnEngine)
{
    int calls = 0;
    std::counting_semaphore<32> fired{0};
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    Coalescer coalescer(engine, 100, [&] {
        EXPECT_TRUE(engine.IsCurrentThread());
        ++calls;
        fired.release();
    });

    ASSERT_EQ(S_OK, coalescer.Trigger());
    for (int i = 1; i < 20; ++i)
    {
        EXPECT_EQ(S_FALSE, coalescer.Trigger());
    }
    ASSERT_TRUE(fired.try_acquire_for(5s));
    EXPECT_FALSE(fired.try_acquire_for(150ms));
    EXPECT_EQ(S_OK, coalescer.Trigger());
    ASSERT_TRUE(fired.try_acquire_for(5s));
    ASSERT_EQ(S_OK, engine.Stop(5000));
    EXPECT_EQ(2, calls);
}

TEST(CoalescerTest, CancelAndDestructionSuppressPendingCallbacks)
{
    int calls = 0;
    std::binary_semaphore finished{0};
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    Coalescer canceled(engine, 30, [&] { ++calls; });
    ASSERT_EQ(S_OK, engine.InvokeSync(
                        [&] {
                            EXPECT_EQ(S_OK, canceled.Trigger());
                            canceled.Cancel();
                            Coalescer temporary(engine, 30, [&] { ++calls; });
                            EXPECT_EQ(S_OK, temporary.Trigger());
                        },
                        5000));
    ASSERT_NE(EngineThread::kInvalidTimer, engine.PostDelayed([&] { finished.release(); }, 100));
    ASSERT_TRUE(finished.try_acquire_for(5s));
    ASSERT_EQ(S_OK, engine.Stop(5000));
    EXPECT_EQ(0, calls);
}

TEST(CoalescerTest, StopClearsPendingWindowAcrossRestart)
{
    int calls = 0;
    EngineThread engine;
    Coalescer coalescer(engine, 60000, [&] { ++calls; });
    EXPECT_TRUE(FAILED(coalescer.Trigger()));
    ASSERT_EQ(S_OK, engine.Start());
    ASSERT_EQ(S_OK, coalescer.Trigger());
    ASSERT_EQ(S_OK, engine.Stop(5000));
    ASSERT_EQ(S_OK, engine.Start());
    EXPECT_EQ(S_OK, coalescer.Trigger());
    ASSERT_EQ(S_OK, engine.Stop(5000));
    EXPECT_EQ(0, calls);
}
} // namespace
