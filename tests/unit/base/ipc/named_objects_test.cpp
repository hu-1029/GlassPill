#include <gp/base/core/strings.h>
#include <gp/base/ipc/named_objects.h>

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <objbase.h>
#include <string>
#include <thread>

namespace
{

using gp::base::core::FormatGuid;
using gp::base::ipc::NamedEvent;
using gp::base::ipc::NamedMutex;
using gp::base::ipc::WaitAny;
using gp::base::ipc::WaitResult;

std::wstring MakeTestObjectName()
{
    GUID guid = {};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    return L"Local\\GlassPill.Test." + FormatGuid(guid);
}

TEST(NamedObjectsTest, NamedEventCrossThreadWaitAndTimeout)
{
    const std::wstring eventName = MakeTestObjectName();

    auto missingOpen = NamedEvent::Open(eventName);
    EXPECT_TRUE(missingOpen.Failed());

    auto evRes = NamedEvent::Create(eventName, false, false);
    ASSERT_TRUE(evRes.Ok());
    auto eventOwner = std::move(evRes).Value();
    EXPECT_TRUE(eventOwner.IsValid());
    EXPECT_FALSE(eventOwner.AlreadyExisted());

    // 未触发前短超时等待应返回 Timeout
    EXPECT_EQ(eventOwner.Wait(15U), WaitResult::Timeout);

    auto openedRes = NamedEvent::Open(eventName);
    ASSERT_TRUE(openedRes.Ok());
    auto eventWaiter = std::move(openedRes).Value();

    std::atomic<bool> workerEntered{false};
    WaitResult workerResult = WaitResult::Failed;

    std::thread worker([&]() noexcept {
        workerEntered.store(true, std::memory_order_release);
        workerResult = eventWaiter.Wait(5000U);
    });

    while (!workerEntered.load(std::memory_order_acquire))
    {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    EXPECT_TRUE(SUCCEEDED(eventOwner.Set()));

    worker.join();
    EXPECT_EQ(workerResult, WaitResult::Signaled);

    // 自动重置事件被消费一次后立即恢复无信号状态
    EXPECT_EQ(eventOwner.Wait(0U), WaitResult::Timeout);

    // 手动重置事件在 Reset 之前可持续被多次 Wait 命中
    const std::wstring manualName = MakeTestObjectName();
    auto manualRes = NamedEvent::Create(manualName, true, true);
    ASSERT_TRUE(manualRes.Ok());
    EXPECT_EQ(manualRes.Value().Wait(0U), WaitResult::Signaled);
    EXPECT_EQ(manualRes.Value().Wait(0U), WaitResult::Signaled);
    EXPECT_TRUE(SUCCEEDED(manualRes.Value().Reset()));
    EXPECT_EQ(manualRes.Value().Wait(10U), WaitResult::Timeout);
}

TEST(NamedObjectsTest, NamedMutexSingleInstanceAndCrossThreadLocking)
{
    const std::wstring mutexName = MakeTestObjectName();

    bool firstExisted = true;
    auto firstRes = NamedMutex::Create(mutexName, &firstExisted);
    ASSERT_TRUE(firstRes.Ok());
    auto firstMutex = std::move(firstRes).Value();
    EXPECT_FALSE(firstExisted);
    EXPECT_FALSE(firstMutex.AlreadyExisted());

    bool secondExisted = false;
    auto secondRes = NamedMutex::Create(mutexName, &secondExisted);
    ASSERT_TRUE(secondRes.Ok());
    auto secondMutex = std::move(secondRes).Value();
    EXPECT_TRUE(secondExisted);
    EXPECT_TRUE(secondMutex.AlreadyExisted());

    ASSERT_EQ(firstMutex.Lock(1000U), WaitResult::Signaled);

    std::atomic<bool> timeoutChecked{false};
    std::atomic<int> sharedState{1};
    WaitResult workerLockResult = WaitResult::Failed;

    std::thread worker([&]() noexcept {
        // 主线程持有期间，工作线程 TryLock 与短超时 Lock 均应失败/超时
        EXPECT_FALSE(secondMutex.TryLock());
        EXPECT_EQ(secondMutex.Lock(20U), WaitResult::Timeout);
        timeoutChecked.store(true, std::memory_order_release);

        workerLockResult = secondMutex.Lock(5000U);
        if (workerLockResult == WaitResult::Signaled)
        {
            sharedState.store(2, std::memory_order_relaxed);
            EXPECT_TRUE(SUCCEEDED(secondMutex.Unlock()));
        }
    });

    while (!timeoutChecked.load(std::memory_order_acquire))
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    EXPECT_EQ(sharedState.load(std::memory_order_relaxed), 1);
    EXPECT_TRUE(SUCCEEDED(firstMutex.Unlock()));

    worker.join();
    EXPECT_EQ(workerLockResult, WaitResult::Signaled);
    EXPECT_EQ(sharedState.load(std::memory_order_relaxed), 2);
}

TEST(NamedObjectsTest, WaitAnyReportsTriggeredHandleIndex)
{
    auto ev0Res = NamedEvent::Create(MakeTestObjectName(), false, false);
    auto ev1Res = NamedEvent::Create(MakeTestObjectName(), false, false);
    ASSERT_TRUE(ev0Res.Ok());
    ASSERT_TRUE(ev1Res.Ok());

    std::array<HANDLE, 2> handles = {ev0Res.Value().Get(), ev1Res.Value().Get()};
    DWORD signaledIndex = 0U;

    EXPECT_EQ(WaitAny(handles, 10U, &signaledIndex), WaitResult::Timeout);

    EXPECT_TRUE(SUCCEEDED(ev1Res.Value().Set()));
    EXPECT_EQ(WaitAny(handles, 1000U, &signaledIndex), WaitResult::Signaled);
    EXPECT_EQ(signaledIndex, 1U);

    // 非法输入（空列表或含空句柄）应安全返回 Failed
    std::array<HANDLE, 1> invalidHandles = {nullptr};
    EXPECT_EQ(WaitAny({}, 0U, &signaledIndex), WaitResult::Failed);
    EXPECT_EQ(WaitAny(invalidHandles, 0U, &signaledIndex), WaitResult::Failed);
}

} // namespace
