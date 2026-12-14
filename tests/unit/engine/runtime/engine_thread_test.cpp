#include <gp/engine/runtime/engine_thread.h>

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <objbase.h>
#include <semaphore>
#include <stdexcept>
#include <thread>
#include <vector>

namespace
{
using gp::engine::runtime::EngineThread;
using namespace std::chrono_literals;
constexpr DWORD kWaitMs = 5000;
constexpr HRESULT kTimeout = HRESULT_FROM_WIN32(ERROR_TIMEOUT);

TEST(EngineThreadTest, PublishesDedicatedStaMessageWindow)
{
    EngineThread engine;
    EXPECT_EQ(nullptr, engine.MessageWindow());
    EXPECT_FALSE(engine.IsCurrentThread());
    ASSERT_EQ(S_OK, engine.Start());
    EXPECT_EQ(S_FALSE, engine.Start());
    const HWND window = engine.MessageWindow();
    ASSERT_NE(nullptr, window);
    EXPECT_FALSE(engine.IsCurrentThread());
    HWND found = nullptr;
    do
    {
        found = ::FindWindowExW(HWND_MESSAGE, found, L"STATIC", nullptr);
    } while (found && found != window);
    EXPECT_EQ(window, found);
    EXPECT_EQ(S_OK, engine.InvokeSync(
                        [&] {
                            EXPECT_TRUE(engine.IsCurrentThread());
                            EXPECT_EQ(::GetCurrentThreadId(), ::GetWindowThreadProcessId(window, nullptr));
                            APTTYPE type{};
                            APTTYPEQUALIFIER qualifier{};
                            ASSERT_EQ(S_OK, ::CoGetApartmentType(&type, &qualifier));
                            EXPECT_TRUE(type == APTTYPE_STA || type == APTTYPE_MAINSTA);
                        },
                        kWaitMs));
    EXPECT_EQ(S_OK, engine.Stop(kWaitMs));
    EXPECT_EQ(nullptr, engine.MessageWindow());
    EXPECT_FALSE(::IsWindow(window));
}

TEST(EngineThreadTest, DrainsInOrderAndRejectsNewTasksAfterStop)
{
    std::vector<int> sequence;
    EngineThread engine;
    EXPECT_TRUE(FAILED(engine.Post([] {})));
    ASSERT_EQ(S_OK, engine.Start());
    for (int i = 0; i < 256; ++i)
    {
        ASSERT_EQ(S_OK, engine.Post([&, i] { sequence.push_back(i); }));
    }
    ASSERT_EQ(S_OK, engine.Stop(kWaitMs));
    ASSERT_EQ(256U, sequence.size());
    for (int i = 0; i < 256; ++i)
    {
        EXPECT_EQ(i, sequence[static_cast<size_t>(i)]);
    }
    EXPECT_TRUE(FAILED(engine.Post([] {})));
    EXPECT_TRUE(FAILED(engine.InvokeSync([] {}, kWaitMs)));
    EXPECT_EQ(EngineThread::kInvalidTimer, engine.PostDelayed([] {}, 1));
}

TEST(EngineThreadTest, ConcurrentProducersDeliverTenThousandTasksExactlyOnce)
{
    constexpr size_t kProducers = 4;
    constexpr size_t kPerProducer = 2500;
    std::array<size_t, kProducers> counts{};
    std::atomic<bool> failed{false};
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    {
        std::vector<std::jthread> producers;
        for (size_t p = 0; p < kProducers; ++p)
        {
            producers.emplace_back([&, p] {
                for (size_t i = 0; i < kPerProducer; ++i)
                {
                    const HRESULT hr = engine.Post([&, p, i] {
                        if (!engine.IsCurrentThread() || counts[p]++ != i)
                        {
                            failed = true;
                        }
                    });
                    if (FAILED(hr))
                    {
                        failed = true;
                    }
                }
            });
        }
    }
    ASSERT_EQ(S_OK, engine.InvokeSync([] {}, kWaitMs));
    EXPECT_FALSE(failed.load());
    for (const auto count : counts)
    {
        EXPECT_EQ(kPerProducer, count);
    }
}

TEST(EngineThreadTest, DelaysOnceAndCancelsEarlierDeadline)
{
    using Clock = std::chrono::steady_clock;
    std::binary_semaphore fired{0};
    Clock::time_point start{};
    Clock::time_point end{};
    bool canceledRan = false;
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    const auto recordTime = [&] {
        end = Clock::now();
        EXPECT_TRUE(engine.IsCurrentThread());
        fired.release();
    };
    const auto schedule = [&] {
        const auto id = engine.PostDelayed([&] { canceledRan = true; }, 30);
        ASSERT_NE(EngineThread::kInvalidTimer, id);
        start = Clock::now();
        ASSERT_NE(EngineThread::kInvalidTimer, engine.PostDelayed(recordTime, 100));
        EXPECT_EQ(S_OK, engine.Cancel(id));
        EXPECT_EQ(S_FALSE, engine.Cancel(id));
    };
    ASSERT_EQ(S_OK, engine.InvokeSync(schedule, kWaitMs));
    ASSERT_TRUE(fired.try_acquire_for(5s));
    ASSERT_EQ(S_OK, engine.Stop(kWaitMs));
    EXPECT_FALSE(canceledRan);
    const std::chrono::duration<double, std::milli> elapsed = end - start;
    EXPECT_NEAR(100.0, elapsed.count(), 50.0);
}

TEST(EngineThreadTest, NestedInvokeRunsInlineAndPropagatesGuardedFailures)
{
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    ASSERT_EQ(S_OK, engine.Post([] { throw std::runtime_error("posted"); }));
    ASSERT_EQ(S_OK, engine.InvokeSync(
                        [&] {
                            bool ran = false;
                            EXPECT_EQ(S_OK, engine.InvokeSync([&] { ran = true; }, 0));
                            EXPECT_TRUE(ran);
                            EXPECT_EQ(E_UNEXPECTED, engine.InvokeSync([] { throw std::runtime_error("nested"); }, 0));
                        },
                        kWaitMs));
    EXPECT_EQ(E_UNEXPECTED, engine.InvokeSync([] { throw std::runtime_error("sync"); }, kWaitMs));
    EXPECT_EQ(S_OK, engine.InvokeSync([] {}, kWaitMs));
}

TEST(EngineThreadTest, TimedOutInvokeSkipsQueuedTask)
{
    std::binary_semaphore release{0};
    bool ran = false;
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    ASSERT_EQ(S_OK, engine.Post([&] { EXPECT_TRUE(release.try_acquire_for(5s)); }));
    EXPECT_EQ(kTimeout, engine.InvokeSync([&] { ran = true; }, 20));
    release.release();
    ASSERT_EQ(S_OK, engine.Stop(kWaitMs));
    EXPECT_FALSE(ran);
}

TEST(EngineThreadTest, StopTimeoutAbandonsQueueAndAllowsRestartAfterExit)
{
    std::binary_semaphore entered{0};
    std::binary_semaphore release{0};
    bool ran = false;
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    ASSERT_EQ(S_OK, engine.Post([&] {
        entered.release();
        EXPECT_TRUE(release.try_acquire_for(5s));
    }));
    ASSERT_TRUE(entered.try_acquire_for(5s));
    EXPECT_EQ(S_OK, engine.Post([&] { ran = true; }));
    EXPECT_EQ(kTimeout, engine.Stop(20));
    EXPECT_TRUE(FAILED(engine.Post([] {})));
    release.release();
    ASSERT_EQ(S_OK, engine.Stop(kWaitMs));
    EXPECT_FALSE(ran);
    ASSERT_EQ(S_OK, engine.Start());
    EXPECT_EQ(S_OK, engine.InvokeSync([&] { EXPECT_EQ(S_FALSE, engine.Stop(kWaitMs)); }, kWaitMs));
    EXPECT_EQ(S_OK, engine.Stop(kWaitMs));
}
} // namespace
