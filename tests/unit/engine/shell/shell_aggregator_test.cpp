#include "shell_aggregator.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <utility>

namespace
{
using gp::engine::shell::MonitorInfo;
using gp::engine::shell::ShellSurface;
using gp::engine::shell::detail::IsShellWindow;
using gp::engine::shell::detail::ShellAggregator;
using gp::engine::shell::detail::WindowSnapshot;

const MonitorInfo kLeft{reinterpret_cast<HMONITOR>(uintptr_t{1}), {-800, 0, 0, 600}, {-800, 0, 0, 560}};
const MonitorInfo kRight{reinterpret_cast<HMONITOR>(uintptr_t{2}), {0, 0, 800, 600}, {0, 0, 800, 560}};
const HWND kFirst = reinterpret_cast<HWND>(uintptr_t{3});
const HWND kSecond = reinterpret_cast<HWND>(uintptr_t{4});

class ShellAggregatorTest : public testing::Test
{
  protected:
    void SetUp() override
    {
        m_model.Reset({kLeft, kRight});
        const auto diff = m_model.Commit();
        ASSERT_EQ(2U, diff.monitors.size());
        EXPECT_TRUE(diff.monitors.front().added);
    }

    ShellAggregator m_model;
    WindowSnapshot m_window{kLeft.handle, {-600, 50, -100, 350}, true};
};

TEST_F(ShellAggregatorTest, IgnoreOnlyOrdinaryMovesWithoutOldOrNewContributions)
{
    constexpr auto app = L"AppWindow";
    const RECT small{20, 20, 120, 120};
    EXPECT_TRUE(m_model.CanIgnoreMove(kFirst, small, app));
    EXPECT_FALSE(m_model.CanIgnoreMove(kFirst, small, L""));
    EXPECT_FALSE(m_model.CanIgnoreMove(kFirst, small, L"windows.ui.core.corewindow"));
    EXPECT_FALSE(m_model.CanIgnoreMove(kFirst, kLeft.work, app));
    EXPECT_FALSE(m_model.CanIgnoreMove(kFirst, kRight.rect, app));
    m_window.zoomed = true;
    m_model.Update(kFirst, m_window);
    EXPECT_FALSE(m_model.CanIgnoreMove(kFirst, small, app));
    EXPECT_TRUE(m_model.CanIgnoreMove(kSecond, small, app));
    m_window.zoomed = false;
    m_window.surface = ShellSurface::TaskView;
    m_model.Update(kFirst, m_window);
    EXPECT_FALSE(m_model.CanIgnoreMove(kFirst, small, app));
    m_model.Remove(kFirst);
    EXPECT_TRUE(m_model.CanIgnoreMove(kFirst, small, app));
}

TEST_F(ShellAggregatorTest, MaximizeRestoreMinimizeAndDestroy)
{
    EXPECT_FALSE(m_model.WasMaximized(kFirst));
    m_window.zoomed = true;
    m_model.Update(kFirst, m_window);
    EXPECT_TRUE(m_model.WasMaximized(kFirst));
    EXPECT_FALSE(m_model.WasMaximized(kSecond));
    const auto diff = m_model.Commit();
    ASSERT_EQ(1U, diff.monitors.size());
    EXPECT_TRUE(diff.monitors[0].maximizedChanged);
    EXPECT_FALSE(diff.monitors[0].fullscreenChanged);
    EXPECT_TRUE(m_model.Current().monitors[0].hasMaximizedWindow);

    m_window.zoomed = false;
    m_model.Update(kFirst, m_window);
    EXPECT_FALSE(m_model.WasMaximized(kFirst));
    EXPECT_EQ(1U, m_model.Commit().monitors.size());
    EXPECT_FALSE(m_model.Current().monitors[0].hasMaximizedWindow);

    m_window.zoomed = true;
    m_model.Update(kFirst, m_window);
    EXPECT_EQ(1U, m_model.Commit().monitors.size());
    m_window.minimized = true;
    m_model.Update(kFirst, m_window);
    EXPECT_FALSE(m_model.WasMaximized(kFirst));
    EXPECT_EQ(1U, m_model.Commit().monitors.size());
    EXPECT_FALSE(m_model.Current().monitors[0].hasMaximizedWindow);
    m_model.Remove(kFirst);
    EXPECT_TRUE(m_model.Commit().monitors.empty());
}

TEST_F(ShellAggregatorTest, MovingLastMaximizedWindowChangesBothMonitorsOnce)
{
    m_window.zoomed = true;
    m_model.Update(kFirst, m_window);
    m_model.Update(kSecond, m_window);
    (void)m_model.Commit();
    const auto sequence = m_model.Current().sequence;
    m_model.Remove(kFirst);
    EXPECT_TRUE(m_model.Commit().monitors.empty());
    EXPECT_EQ(sequence, m_model.Current().sequence);

    m_window.monitor = kRight.handle;
    m_model.Update(kSecond, m_window);
    const auto diff = m_model.Commit();
    ASSERT_EQ(2U, diff.monitors.size());
    EXPECT_TRUE(diff.monitors[0].maximizedChanged);
    EXPECT_TRUE(diff.monitors[1].maximizedChanged);
    EXPECT_FALSE(m_model.Current().monitors[0].hasMaximizedWindow);
    EXPECT_TRUE(m_model.Current().monitors[1].hasMaximizedWindow);
    EXPECT_EQ(sequence + 1, m_model.Current().sequence);
}

TEST_F(ShellAggregatorTest, CloakUncloakAndIndependentSurfaces)
{
    m_window.surface = ShellSurface::StartMenu;
    m_window.tool = true;
    m_window.rect = kLeft.rect;
    m_window.cloaked = true;
    m_model.Update(kFirst, m_window);
    EXPECT_TRUE(m_model.Commit().monitors.empty());
    m_window.cloaked = false;
    m_model.Update(kFirst, m_window);
    auto other = m_window;
    other.monitor = kRight.handle;
    other.surface = ShellSurface::Search;
    m_model.Update(kSecond, other);
    const auto diff = m_model.Commit();
    ASSERT_EQ(2U, diff.monitors.size());
    EXPECT_TRUE(diff.monitors[0].startChanged);
    EXPECT_TRUE(diff.monitors[1].searchChanged);
    EXPECT_TRUE(m_model.Current().monitors[0].startOpen);
    EXPECT_FALSE(m_model.Current().monitors[0].hasFullscreenWindow);
    EXPECT_FALSE(m_model.Current().monitors[0].searchOpen);
    EXPECT_TRUE(m_model.Current().monitors[1].searchOpen);

    m_window.cloaked = true;
    m_model.Update(kFirst, m_window);
    EXPECT_EQ(1U, m_model.Commit().monitors.size());
    EXPECT_FALSE(m_model.Current().monitors[0].startOpen);
    EXPECT_TRUE(m_model.Current().monitors[1].searchOpen);
    other.surface = ShellSurface::TaskView;
    m_model.Update(kSecond, other);
    const auto changed = m_model.Commit();
    ASSERT_EQ(1U, changed.monitors.size());
    EXPECT_TRUE(changed.monitors[0].taskViewChanged);
    EXPECT_TRUE(changed.monitors[0].searchChanged);
    EXPECT_TRUE(m_model.Current().monitors[1].taskViewOpen);
}

TEST_F(ShellAggregatorTest, DistinguishesWorkAreaFromFullscreenAndIgnoresTransientChanges)
{
    m_window.rect = kLeft.work;
    m_model.Update(kFirst, m_window);
    (void)m_model.Commit();
    EXPECT_TRUE(m_model.Current().monitors[0].hasMaximizedWindow);
    EXPECT_FALSE(m_model.Current().monitors[0].hasFullscreenWindow);
    m_window.rect = kLeft.rect;
    m_model.Update(kFirst, m_window);
    const auto diff = m_model.Commit();
    ASSERT_EQ(1U, diff.monitors.size());
    EXPECT_TRUE(diff.monitors[0].fullscreenChanged);
    EXPECT_FALSE(diff.monitors[0].maximizedChanged);
    const auto sequence = m_model.Current().sequence;
    m_model.Remove(kFirst);
    m_model.Update(kFirst, m_window);
    EXPECT_TRUE(m_model.Commit().monitors.empty());
    EXPECT_EQ(sequence, m_model.Current().sequence);
}

TEST_F(ShellAggregatorTest, ExcludesNonApplicationWindows)
{
    for (const auto name : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
    {
        EXPECT_TRUE(IsShellWindow(name));
    }
    EXPECT_FALSE(IsShellWindow(L"CabinetWClass"));
    m_window.zoomed = true;
    for (const auto flag : {&WindowSnapshot::child, &WindowSnapshot::cloaked, &WindowSnapshot::tool,
                            &WindowSnapshot::shellWindow, &WindowSnapshot::visible})
    {
        auto ignored = m_window;
        ignored.*flag = !(ignored.*flag);
        m_model.Update(kFirst, ignored);
        EXPECT_TRUE(m_model.Commit().monitors.empty());
    }
}

TEST_F(ShellAggregatorTest, RebuildPreservesPreviousSnapshotForDiff)
{
    EXPECT_TRUE(m_model.SameLayout({kRight, kLeft}));
    auto scaled = kLeft;
    scaled.dpi = 144;
    EXPECT_FALSE(m_model.SameLayout({scaled, kRight}));
    ShellAggregator fresh;
    fresh.Reset({scaled});
    m_model.ReplaceWindows(std::move(fresh));
    const auto diff = m_model.Commit();
    ASSERT_EQ(1U, diff.monitors.size());
    EXPECT_TRUE(diff.monitors[0].removed);
    EXPECT_EQ(kRight.handle, diff.monitors[0].monitor);
}
} // namespace
