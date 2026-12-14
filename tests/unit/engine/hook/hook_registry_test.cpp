#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/engine/hook/hook_registry.h>
#include <gp/engine/runtime/service_registry.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <objbase.h>
#include <thread>

namespace
{
using gp::engine::hook::HookRegistry;
using gp::engine::hook::HookSpec;
using gp::engine::hook::MakeHook;
using Function = int(int) noexcept;

template <class Fn>
concept Compatible = requires(Function*& original, Fn* detour) { MakeHook("check", original, detour); };
static_assert(Compatible<Function>);
static_assert(!Compatible<long(int) noexcept>);
static_assert(!Compatible<int(int, int) noexcept>);
static_assert(!Compatible<int(int)>);

// 保留足够长且互不相同的函数入口，间接调用避免发布构建传播返回值。
volatile int g_bias = 7;
__declspec(noinline) int Add(int value) noexcept
{
    return value + g_bias;
}
__declspec(noinline) int Multiply(int value) noexcept
{
    return value * g_bias;
}

Function* g_add = Add;
Function* g_multiply = Multiply;
Function* volatile g_callAdd = Add;
Function* volatile g_callMultiply = Multiply;

__declspec(noinline) int AddHook(int value) noexcept
{
    return g_add(value) + 100;
}
__declspec(noinline) int MultiplyHook(int value) noexcept
{
    return g_multiply(value) + 200;
}

TEST(HookRegistryTest, ServiceOwnsGroupAndSnapshotKeepsOriginalEntry)
{
    gp::engine::runtime::ServiceRegistry services;
    services.Register(std::make_shared<HookRegistry>());
    auto& registry = services.Require<HookRegistry>();
    ASSERT_EQ(g_callAdd(3), 10);
    {
        const std::string name = "add";
        const std::array hooks{MakeHook(name, g_add, AddHook)};
        ASSERT_EQ(registry.InstallGroup(std::string("feature"), hooks), S_OK);
    }
    EXPECT_TRUE(registry.IsInstalled("feature"));
    EXPECT_TRUE(g_add != Add);
    EXPECT_EQ(g_add(3), 10);
    EXPECT_EQ(g_callAdd(3), 110);
    const auto snapshot = registry.Snapshot();
    ASSERT_EQ(snapshot.size(), 1U);
    const auto& info = snapshot.front();
    EXPECT_EQ(info.group, "feature");
    EXPECT_EQ(info.name, "add");
    EXPECT_EQ(info.target, reinterpret_cast<void*>(Add));
    const auto module = gp::base::os::GetCurrentModule();
    EXPECT_EQ(info.module, gp::base::os::GetModulePath(module).Value());
    EXPECT_EQ(info.offset, reinterpret_cast<uintptr_t>(Add) - reinterpret_cast<uintptr_t>(module));
    services.Clear();
    EXPECT_TRUE(g_add == Add);
    EXPECT_EQ(g_callAdd(3), 10);
}

class LoggedHookTest : public testing::Test
{
  protected:
    void SetUp() override
    {
        GUID id{};
        ASSERT_EQ(::CoCreateGuid(&id), S_OK);
        m_directory = std::filesystem::temp_directory_path() / (L"GlassPill.Hook." + gp::base::core::FormatGuid(id));
        gp::base::log::LogConfig config;
        config.directory = m_directory.wstring();
        config.fileBaseName = L"hook";
        config.debuggerOutput = false;
        gp::base::log::InitializeLogging(config);
    }

    void TearDown() override
    {
        gp::base::log::ShutdownLogging();
        std::error_code error;
        std::filesystem::remove_all(m_directory, error);
    }

    std::filesystem::path m_directory;
};

TEST_F(LoggedHookTest, InvalidMiddleTargetAbortsGroupAndLogsHookName)
{
    int data = 0;
    void* invalid = &data;
    const std::array hooks{MakeHook("add", g_add, AddHook),
                           HookSpec{"data", &invalid, reinterpret_cast<void*>(AddHook)},
                           MakeHook("multiply", g_multiply, MultiplyHook)};
    HookRegistry registry;
    EXPECT_EQ(registry.InstallGroup("batch", hooks), HRESULT_FROM_WIN32(ERROR_INVALID_ADDRESS));
    EXPECT_FALSE(registry.IsInstalled("batch"));
    EXPECT_TRUE(registry.Snapshot().empty());
    EXPECT_TRUE(g_add == Add);
    EXPECT_TRUE(g_multiply == Multiply);
    EXPECT_EQ(g_callAdd(3), 10);
    EXPECT_EQ(g_callMultiply(3), 21);
    const auto logs = gp::base::log::SnapshotRecent();
    EXPECT_TRUE(std::any_of(logs.begin(), logs.end(), [](const auto& line) {
        return line.find("group 'batch' failed: hook='data'") != std::string::npos;
    }));
    const std::array valid{hooks.front(), hooks.back()};
    ASSERT_EQ(registry.InstallGroup("batch", valid), S_OK);
    EXPECT_EQ(g_callAdd(3), 110);
    EXPECT_EQ(g_callMultiply(3), 221);
    ASSERT_EQ(registry.UninstallGroup("batch"), S_OK);
    EXPECT_EQ(g_callAdd(3), 10);
    EXPECT_EQ(g_callMultiply(3), 21);
    EXPECT_EQ(registry.UninstallGroup("batch"), S_FALSE);
}

TEST_F(LoggedHookTest, UninstallAllRemovesGroupsInReverseOrder)
{
    HookRegistry registry;
    const std::array first{MakeHook("add", g_add, AddHook)};
    const std::array second{MakeHook("multiply", g_multiply, MultiplyHook)};
    ASSERT_EQ(registry.InstallGroup("first", first), S_OK);
    ASSERT_EQ(registry.InstallGroup("second", second), S_OK);
    registry.UninstallAll();
    EXPECT_TRUE(registry.Snapshot().empty());
    EXPECT_EQ(g_callAdd(3), 10);
    EXPECT_EQ(g_callMultiply(3), 21);
    const auto logs = gp::base::log::SnapshotRecent();
    const auto findRemoval = [&](std::string_view message) {
        return std::find_if(logs.begin(), logs.end(),
                            [&](const auto& line) { return line.find(message) != std::string::npos; });
    };
    const auto firstRemoved = findRemoval("uninstall group 'first' ok");
    ASSERT_TRUE(firstRemoved != logs.end());
    EXPECT_TRUE(findRemoval("uninstall group 'second' ok") < firstRemoved);
}

TEST(HookRegistryTest, RejectsInvalidSlotsSelfHooksAndDuplicateTargetsAcrossServices)
{
    Function* alias = Add;
    Function* replacement = AddHook;
    HookRegistry registry;
    HookRegistry another;
    const std::array badSlot{HookSpec{"invalid", nullptr, reinterpret_cast<void*>(AddHook)}};
    EXPECT_EQ(registry.InstallGroup("bad", badSlot), E_POINTER);
    const std::array self{MakeHook("self", g_add, Add)};
    EXPECT_TRUE(FAILED(registry.InstallGroup("self", self)));
    const std::array hooks{MakeHook("add", g_add, AddHook)};
    const std::array duplicate{MakeHook("alias", alias, MultiplyHook)};
    const std::array both{hooks.front(), duplicate.front()};
    EXPECT_TRUE(FAILED(registry.InstallGroup("both", both)));
    ASSERT_EQ(registry.InstallGroup("one", hooks), S_OK);
    EXPECT_EQ(registry.InstallGroup("one", hooks), HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    EXPECT_TRUE(FAILED(registry.InstallGroup("two", hooks)));
    EXPECT_TRUE(FAILED(another.InstallGroup("other", duplicate)));
    const std::array recursive{MakeHook("cycle", replacement, MultiplyHook)};
    EXPECT_TRUE(FAILED(another.InstallGroup("cycle", recursive)));
    EXPECT_TRUE(another.Snapshot().empty());
    EXPECT_EQ(g_callAdd(3), 110);
    ASSERT_EQ(registry.UninstallGroup("one"), S_OK);
    EXPECT_FALSE(registry.IsInstalled("one"));
    EXPECT_TRUE(g_add == Add);
    EXPECT_EQ(g_callAdd(3), 10);
}

TEST(HookRegistryTest, FailedDetachKeepsWholeGroupForRetry)
{
    HookRegistry registry;
    const std::array hooks{MakeHook("add", g_add, AddHook), MakeHook("multiply", g_multiply, MultiplyHook)};
    ASSERT_EQ(registry.InstallGroup("both", hooks), S_OK);
    // 模拟外部误写：第二项已排队拆除，第一项失效时必须中止整个事务。
    auto* saved = g_add;
    g_add = nullptr;
    const HRESULT hr = registry.UninstallGroup("both");
    g_add = saved;
    ASSERT_TRUE(FAILED(hr));
    EXPECT_EQ(registry.Snapshot().size(), 2U);
    EXPECT_EQ(g_callAdd(3), 110);
    EXPECT_EQ(g_callMultiply(3), 221);
    ASSERT_EQ(registry.UninstallGroup("both"), S_OK);
    EXPECT_EQ(g_callAdd(3), 10);
    EXPECT_EQ(g_callMultiply(3), 21);
}

TEST(HookRegistryTest, OtherThreadsKeepCallingDuringInstallation)
{
    HookRegistry registry;
    std::atomic<int> before{0};
    std::atomic<int> after{0};
    std::atomic<bool> invalid{false};
    std::array<std::jthread, 4> workers;
    for (auto& worker : workers)
    {
        worker = std::jthread([&](std::stop_token stop) {
            bool sawBefore = false;
            bool sawAfter = false;
            while (!stop.stop_requested())
            {
                const int result = g_callAdd(3);
                if (result == 10 && !sawBefore)
                {
                    sawBefore = true;
                    ++before;
                }
                else if (result == 110 && !sawAfter)
                {
                    sawAfter = true;
                    ++after;
                }
                else if (result != 10 && result != 110)
                {
                    invalid = true;
                }
            }
        });
    }
    const auto waitForAll = [&](const std::atomic<int>& count) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (count.load() != static_cast<int>(workers.size()) && std::chrono::steady_clock::now() < end)
        {
            std::this_thread::yield();
        }
        return count.load() == static_cast<int>(workers.size());
    };
    ASSERT_TRUE(waitForAll(before));
    const std::array hooks{MakeHook("add", g_add, AddHook)};
    ASSERT_EQ(registry.InstallGroup("concurrent", hooks), S_OK);
    EXPECT_TRUE(waitForAll(after));
    for (auto& worker : workers)
    {
        worker.request_stop();
        worker.join();
    }
    EXPECT_FALSE(invalid.load());
    ASSERT_EQ(registry.UninstallGroup("concurrent"), S_OK);
    EXPECT_EQ(g_callAdd(3), 10);
}
} // namespace
