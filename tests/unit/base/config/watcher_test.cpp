#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/config/watcher.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/registry.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <objbase.h>
#include <string>
#include <thread>

namespace
{

using gp::base::config::ConfigStore;
using gp::base::config::ConfigWatcher;
using gp::base::config::CreateRegistryBackend;
using gp::base::config::Setting;
using gp::base::core::FormatGuid;
using gp::base::core::MakeScopeExit;
using gp::base::os::RegKey;

TEST(ConfigWatcherTest, NotifiesCoalescesAndStopsCleanly)
{
    GUID guid = {};
    ASSERT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    const std::wstring guidName = FormatGuid(guid);
    const std::wstring parentPath = L"Software\\GlassPill.Test";
    const std::wstring testRootPath = parentPath + L"\\" + guidName;

    ConfigWatcher watcher;
    const auto cleanupGuard = MakeScopeExit([&]() noexcept {
        watcher.Stop();
        if (auto parent = RegKey::Open(HKEY_CURRENT_USER, parentPath, KEY_WRITE | DELETE); parent.Ok())
        {
            (void)parent.Value().DeleteSubTree(guidName);
        }
    });

    ConfigStore store(CreateRegistryBackend(HKEY_CURRENT_USER, testRootPath));
    constexpr Setting<uint32_t> kCounter{L"Sub", L"Counter", 0U};

    // 先确保根键存在
    ASSERT_TRUE(SUCCEEDED(store.Set(kCounter, 0U)));

    std::mutex cvMutex;
    std::condition_variable cv;
    std::atomic<int> callbackCount{0};

    ASSERT_TRUE(SUCCEEDED(watcher.Start(
        HKEY_CURRENT_USER, testRootPath,
        [&]() {
            callbackCount.fetch_add(1, std::memory_order_relaxed);
            const std::lock_guard<std::mutex> lock(cvMutex);
            cv.notify_all();
        },
        80U)));
    EXPECT_TRUE(watcher.IsRunning());

    // 1. 写入一次值后 1 秒内收到回调
    ASSERT_TRUE(SUCCEEDED(store.Set(kCounter, 1U)));
    {
        std::unique_lock<std::mutex> lock(cvMutex);
        const bool received = cv.wait_for(lock, std::chrono::seconds(1), [&]() noexcept {
            const int current = callbackCount.load(std::memory_order_relaxed);
            return current >= 1;
        });
        ASSERT_TRUE(received);
    }

    // 等待合并周期静默，准备连续写入测试
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    callbackCount.store(0, std::memory_order_relaxed);

    // 2. 短时间内连续 10 次写入应合并为 1~2 次回调
    for (uint32_t i = 2U; i < 12U; ++i)
    {
        ASSERT_TRUE(SUCCEEDED(store.Set(kCounter, i)));
    }
    {
        std::unique_lock<std::mutex> lock(cvMutex);
        const bool received = cv.wait_for(lock, std::chrono::seconds(1), [&]() noexcept {
            const int current = callbackCount.load(std::memory_order_relaxed);
            return current >= 1;
        });
        ASSERT_TRUE(received);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const int burstCallbacks = callbackCount.load(std::memory_order_relaxed);
    EXPECT_GE(burstCallbacks, 1);
    EXPECT_LE(burstCallbacks, 2);

    // 3. Stop() 后再次写入绝不再回调
    watcher.Stop();
    EXPECT_FALSE(watcher.IsRunning());
    callbackCount.store(0, std::memory_order_relaxed);

    for (uint32_t i = 20U; i < 25U; ++i)
    {
        ASSERT_TRUE(SUCCEEDED(store.Set(kCounter, i)));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_EQ(callbackCount.load(std::memory_order_relaxed), 0);
}

} // namespace
