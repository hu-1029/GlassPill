#include "shell_aggregator.h"

#include <gp/base/core/strings.h>
#include <gp/engine/shell/taskbar_locator.h>

#include <algorithm>
#include <utility>

namespace gp::engine::shell::detail
{
namespace
{
bool Covers(const RECT& window, const RECT& area) noexcept
{
    return area.left < area.right && area.top < area.bottom && window.left <= area.left && window.top <= area.top &&
           window.right >= area.right && window.bottom >= area.bottom;
}

MonitorShellState Classify(const WindowSnapshot& window, const MonitorInfo& monitor) noexcept
{
    MonitorShellState flags{monitor.handle};
    if (window.Excluded())
    {
        return flags;
    }

    // 浮层可能本身就是工具窗口，且常覆盖整个屏幕，必须先独立识别。
    if (window.surface)
    {
        flags.startOpen = window.surface == ShellSurface::StartMenu;
        flags.searchOpen = window.surface == ShellSurface::Search;
        flags.taskViewOpen = window.surface == ShellSurface::TaskView;
    }
    else if (!window.tool)
    {
        flags.hasMaximizedWindow = window.zoomed || Covers(window.rect, monitor.work);
        flags.hasFullscreenWindow = Covers(window.rect, monitor.rect);
    }
    return flags;
}

void SetMembership(std::unordered_set<HWND>& members, HWND hwnd, bool present)
{
    if (present)
    {
        members.insert(hwnd);
    }
    else
    {
        members.erase(hwnd);
    }
}

MonitorShellDiff Difference(const MonitorShellState& before, const MonitorShellState& after) noexcept
{
    return {after.monitor ? after.monitor : before.monitor,
            !before.monitor,
            !after.monitor,
            before.hasMaximizedWindow != after.hasMaximizedWindow,
            before.startOpen != after.startOpen,
            before.searchOpen != after.searchOpen,
            before.taskViewOpen != after.taskViewOpen,
            before.hasFullscreenWindow != after.hasFullscreenWindow};
}
} // namespace

bool IsShellWindow(std::wstring_view className) noexcept
{
    using base::core::EqualsIgnoreCase;
    return EqualsIgnoreCase(className, L"Progman") || EqualsIgnoreCase(className, L"WorkerW") ||
           EqualsIgnoreCase(className, kPrimaryTaskbarClass) || EqualsIgnoreCase(className, kSecondaryTaskbarClass);
}

void ShellAggregator::Windows::Set(HWND hwnd, const MonitorShellState& flags)
{
    SetMembership(maximized, hwnd, flags.hasMaximizedWindow);
    SetMembership(fullscreen, hwnd, flags.hasFullscreenWindow);
    SetMembership(start, hwnd, flags.startOpen);
    SetMembership(search, hwnd, flags.searchOpen);
    SetMembership(taskView, hwnd, flags.taskViewOpen);
}

MonitorShellState ShellAggregator::Windows::Read(HMONITOR monitor) const noexcept
{
    return {monitor, !maximized.empty(), !start.empty(), !search.empty(), !taskView.empty(), !fullscreen.empty()};
}

void ShellAggregator::Reset(std::vector<MonitorInfo> monitors)
{
    m_windows = std::vector<Windows>(monitors.size());
    m_layout = std::move(monitors);
}

void ShellAggregator::ReplaceWindows(ShellAggregator&& fresh) noexcept
{
    // 保留已发布快照，到整轮枚举成功后一次性切换，仍可比较移除的显示器。
    m_layout = std::move(fresh.m_layout);
    m_windows = std::move(fresh.m_windows);
}

bool ShellAggregator::SameLayout(const std::vector<MonitorInfo>& monitors) const noexcept
{
    const auto sameRect = [](const RECT& a, const RECT& b) {
        return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
    };
    if (monitors.size() != m_layout.size())
    {
        return false;
    }
    for (const auto& monitor : monitors)
    {
        const auto* old = FindMonitor(m_layout, monitor.handle);
        if (!old || old->epoch != monitor.epoch || old->dpi != monitor.dpi || old->primary != monitor.primary ||
            !sameRect(old->rect, monitor.rect) || !sameRect(old->work, monitor.work))
        {
            return false;
        }
    }
    return true;
}

void ShellAggregator::Update(HWND hwnd, const WindowSnapshot& window)
{
    // 只访问这个句柄。跨屏、隐藏和还原都在同一帧撤回旧贡献。
    for (size_t i = 0; i < m_layout.size(); ++i)
    {
        const auto& monitor = m_layout[i];
        m_windows[i].Set(hwnd, window.monitor == monitor.handle ? Classify(window, monitor) : MonitorShellState{});
    }
}

void ShellAggregator::Remove(HWND hwnd)
{
    Update(hwnd, {});
}

bool ShellAggregator::WasMaximized(HWND hwnd) const noexcept
{
    return std::ranges::any_of(m_windows, [hwnd](const auto& windows) { return windows.maximized.contains(hwnd); });
}

bool ShellAggregator::HasContribution(HWND hwnd) const noexcept
{
    return std::ranges::any_of(m_windows, [hwnd](const auto& windows) {
        return windows.maximized.contains(hwnd) || windows.fullscreen.contains(hwnd) || windows.start.contains(hwnd) ||
               windows.search.contains(hwnd) || windows.taskView.contains(hwnd);
    });
}

bool ShellAggregator::CanIgnoreMove(HWND hwnd, const RECT& rect, std::wstring_view className) const noexcept
{
    // 调用方已排除 IsZoomed。还原、跨屏和浮层隐藏必须撤回旧贡献。
    if (className.empty() || m_layout.empty() || HasContribution(hwnd))
    {
        return false;
    }
    // 浮层尺寸可能很小。这里只按类名保守筛选，避免在 WinEvent 内查询进程或标题。
    for (const auto& rule : DefaultSurfaceWindowRules())
    {
        if (rule.className.empty() || base::core::EqualsIgnoreCase(className, rule.className))
        {
            return false;
        }
    }
    // 无边框窗口不一定具有 WS_MAXIMIZE。与 Classify 共用覆盖判定，包含负坐标副屏。
    return std::ranges::none_of(
        m_layout, [&](const auto& monitor) { return Covers(rect, monitor.work) || Covers(rect, monitor.rect); });
}

ShellStateDiff ShellAggregator::Commit()
{
    ShellStateDiff diff;
    // 拖动跨越多帧但不改变聚合结果时，不分配或复制显示器快照。
    if (m_layout.size() == m_state.monitors.size())
    {
        size_t i = 0;
        while (i < m_layout.size() && m_windows[i].Read(m_layout[i].handle) == m_state.monitors[i])
        {
            ++i;
        }
        if (i == m_layout.size())
        {
            return diff;
        }
    }
    ShellState next;
    next.monitors.reserve(m_layout.size());
    for (size_t i = 0; i < m_layout.size(); ++i)
    {
        const auto state = m_windows[i].Read(m_layout[i].handle);
        next.monitors.push_back(state);
        const auto old = std::ranges::find(m_state.monitors, state.monitor, &MonitorShellState::monitor);
        if (old == m_state.monitors.end() || *old != state)
        {
            diff.monitors.push_back(Difference(old == m_state.monitors.end() ? MonitorShellState{} : *old, state));
        }
    }
    for (const auto& old : m_state.monitors)
    {
        if (!FindMonitor(m_layout, old.monitor))
        {
            diff.monitors.push_back(Difference(old, {}));
        }
    }
    if (!diff.monitors.empty())
    {
        next.sequence = m_state.sequence + 1;
        m_state = std::move(next);
    }
    return diff;
}
} // namespace gp::engine::shell::detail
