#include <gp/base/core/scope.h>
#include <gp/engine/shell/monitor.h>

#include "display_binding.h"

#include <gtest/gtest.h>

#include <cwchar>

namespace
{

using gp::engine::shell::EnumerateMonitors;
using gp::engine::shell::FindMonitor;
using gp::engine::shell::FindMonitorForWindow;
using gp::engine::shell::FindPrimaryMonitor;
using gp::engine::shell::MonitorInfo;

TEST(ShellMonitorTest, BindOnlyMatchingSourceAndGeneration)
{
    using namespace gp::contracts::ipc;
    using gp::engine::shell::detail::ResolvePublishedBinding;
    DisplaySnapshot s{};
    s.epoch = {77, 2};
    s.build = 22631;
    s.architecture = IMAGE_FILE_MACHINE_AMD64;
    s.status = S_OK;
    s.count = 2;
    s.targets[0] = {91, {0, 0, 800, 600}, {0, 0, 800, 560}, 96, 0, 60, 1, 1, S_OK, L"PRIMARY"};
    s.targets[1] = {92, {-800, 0, 0, 600}, {-800, 0, 0, 560}, 144, 0, 60, 1, 0, S_OK, L"LEFT"};
    MONITORINFOEXW current{};
    current.rcMonitor = {-800, 0, 0, 600};
    current.rcWork = {-800, 0, 0, 560};
    (void)wcscpy_s(current.szDevice, L"left");
    current.szDevice[CCHDEVICENAME - 1] = L'!';
    ASSERT_EQ(ValidateDisplays(s), S_OK);
    MonitorInfo pending{nullptr, current.rcMonitor, current.rcWork, 144, false, s.epoch};
    auto binding = ResolvePublishedBinding(pending, current, s);
    ASSERT_TRUE(binding);
    EXPECT_EQ(binding.Value().key, 92U);
    EXPECT_FALSE(binding.Value().needsRebind);
    ++s.epoch.generation;
    EXPECT_EQ(ResolvePublishedBinding(pending, current, s).Error(), kDisplayStale);
    pending.epoch = s.epoch;
    s.targets[1].identity = kDisplayUnsupported;
    s.targets[1].key = 0;
    binding = ResolvePublishedBinding(pending, current, s);
    ASSERT_TRUE(binding);
    EXPECT_EQ(binding.Value().key, 0U);
    EXPECT_TRUE(binding.Value().needsRebind);
    (void)wcscpy_s(current.szDevice, L"NEW");
    EXPECT_EQ(ResolvePublishedBinding(pending, current, s).Error(), kDisplayStale);
    std::wmemset(current.szDevice, L'X', CCHDEVICENAME);
    EXPECT_EQ(ResolvePublishedBinding(pending, current, s).Error(), kDisplayStale);
}

TEST(ShellMonitorTest, EnumeratesAtLeastOneMonitorWithSinglePrimary)
{
    std::vector<MonitorInfo> monitors = EnumerateMonitors();
    ASSERT_FALSE(monitors.empty());

    size_t primaryCount = 0U;
    for (const MonitorInfo& monitor : monitors)
    {
        EXPECT_NE(nullptr, monitor.handle);
        EXPECT_GT(monitor.rect.right, monitor.rect.left);
        EXPECT_GT(monitor.rect.bottom, monitor.rect.top);
        EXPECT_GE(monitor.dpi, 96U);
        if (monitor.primary)
        {
            ++primaryCount;
        }
    }

    EXPECT_EQ(1U, primaryCount);

    MonitorInfo* primary = FindPrimaryMonitor(monitors);
    ASSERT_NE(nullptr, primary);
    EXPECT_TRUE(primary->primary);

    const std::vector<MonitorInfo>& constMonitors = monitors;
    const MonitorInfo* constPrimary = FindPrimaryMonitor(constMonitors);
    EXPECT_EQ(primary, constPrimary);

    EXPECT_EQ(primary, FindMonitor(monitors, primary->handle));
    EXPECT_EQ(constPrimary, FindMonitor(constMonitors, primary->handle));
    EXPECT_EQ(nullptr, FindMonitor(monitors, nullptr));
    EXPECT_EQ(nullptr, FindMonitor(constMonitors, nullptr));
}

TEST(ShellMonitorTest, FindsMonitorForNormalWindow)
{
    const std::vector<MonitorInfo> monitors = EnumerateMonitors();
    ASSERT_FALSE(monitors.empty());

    const HWND hwnd = ::CreateWindowExW(0U, L"STATIC", L"GlassPillMonitorTest", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100,
                                        nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    ASSERT_NE(nullptr, hwnd);
    const auto destroyGuard = gp::base::core::MakeScopeExit([hwnd]() noexcept { ::DestroyWindow(hwnd); });

    const MonitorInfo* found = FindMonitorForWindow(monitors, hwnd);
    ASSERT_NE(nullptr, found);
    EXPECT_NE(nullptr, found->handle);
    EXPECT_EQ(nullptr, FindMonitorForWindow(monitors, nullptr));
}

} // namespace
