#include <gp/base/core/scope.h>
#include <gp/engine/shell/monitor.h>

#include <gtest/gtest.h>

namespace
{

using gp::engine::shell::EnumerateMonitors;
using gp::engine::shell::FindMonitor;
using gp::engine::shell::FindMonitorForWindow;
using gp::engine::shell::FindPrimaryMonitor;
using gp::engine::shell::MonitorInfo;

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
