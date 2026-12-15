#include <gp/base/core/scope.h>
#include <gp/engine/shell/taskbar_locator.h>

#include <gtest/gtest.h>

namespace
{

using gp::engine::shell::DeduceTaskbarEdge;
using gp::engine::shell::EnumerateTaskbars;
using gp::engine::shell::FindTaskbarForMonitor;
using gp::engine::shell::FindXamlHostChild;
using gp::engine::shell::kXamlHostChildClasses;
using gp::engine::shell::TaskbarWindow;

TEST(TaskbarLocatorTest, DeducesAllFourEdgesOnPrimaryAndSecondaryMonitors)
{
    constexpr RECT kPrimaryMonitor{0, 0, 1920, 1080};
    EXPECT_EQ(ABE_BOTTOM, DeduceTaskbarEdge(RECT{0, 1032, 1920, 1080}, kPrimaryMonitor));
    EXPECT_EQ(ABE_TOP, DeduceTaskbarEdge(RECT{0, 0, 1920, 48}, kPrimaryMonitor));
    EXPECT_EQ(ABE_LEFT, DeduceTaskbarEdge(RECT{0, 0, 64, 1080}, kPrimaryMonitor));
    EXPECT_EQ(ABE_RIGHT, DeduceTaskbarEdge(RECT{1856, 0, 1920, 1080}, kPrimaryMonitor));

    // 副屏位于主屏左侧时坐标为负值，同样应准确推导停靠边。
    constexpr RECT kLeftMonitor{-1920, 0, 0, 1080};
    EXPECT_EQ(ABE_BOTTOM, DeduceTaskbarEdge(RECT{-1920, 1032, 0, 1080}, kLeftMonitor));
    EXPECT_EQ(ABE_TOP, DeduceTaskbarEdge(RECT{-1920, 0, 0, 48}, kLeftMonitor));
    EXPECT_EQ(ABE_LEFT, DeduceTaskbarEdge(RECT{-1920, 0, -1856, 1080}, kLeftMonitor));
    EXPECT_EQ(ABE_RIGHT, DeduceTaskbarEdge(RECT{-64, 0, 0, 1080}, kLeftMonitor));

    // 空矩形安全回退为默认底部停靠。
    EXPECT_EQ(ABE_BOTTOM, DeduceTaskbarEdge(RECT{0, 0, 0, 0}, kPrimaryMonitor));
}

TEST(TaskbarLocatorTest, EnumerateTaskbarsIsSafeOnCiAndReturnsValidEntries)
{
    EXPECT_FALSE(kXamlHostChildClasses.empty());

    const std::vector<TaskbarWindow> taskbars = EnumerateTaskbars();
    for (const TaskbarWindow& taskbar : taskbars)
    {
        EXPECT_NE(nullptr, taskbar.hwnd);
        EXPECT_TRUE(::IsWindow(taskbar.hwnd) != FALSE);
        EXPECT_TRUE(taskbar.edge == ABE_LEFT || taskbar.edge == ABE_TOP || taskbar.edge == ABE_RIGHT ||
                    taskbar.edge == ABE_BOTTOM);
    }

    EXPECT_EQ(nullptr, FindTaskbarForMonitor(nullptr));
    EXPECT_EQ(nullptr, FindXamlHostChild(nullptr));
}

TEST(TaskbarLocatorTest, FindXamlHostChildReturnsNullWhenNoBridgeExists)
{
    const HWND hwnd = ::CreateWindowExW(0U, L"STATIC", L"GlassPillTaskbarHostTest", WS_OVERLAPPEDWINDOW, 0, 0, 120, 80,
                                        nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    ASSERT_NE(nullptr, hwnd);
    const auto destroyGuard = gp::base::core::MakeScopeExit([hwnd]() noexcept { ::DestroyWindow(hwnd); });

    EXPECT_EQ(nullptr, FindXamlHostChild(hwnd));
}

} // namespace
