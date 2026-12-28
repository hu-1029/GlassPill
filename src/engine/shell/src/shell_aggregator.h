#pragma once

#include <gp/engine/shell/monitor.h>
#include <gp/engine/shell/shell_state.h>
#include <gp/engine/shell/shell_surfaces.h>

#include <optional>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace gp::engine::shell::detail
{
struct WindowSnapshot
{
    HMONITOR monitor = nullptr;
    RECT rect{};
    bool visible = false;
    bool child = false;
    bool minimized = false;
    bool cloaked = false;
    bool shellWindow = false;
    bool tool = false;
    bool zoomed = false;
    std::optional<ShellSurface> surface{};

    [[nodiscard]] bool Excluded() const noexcept
    {
        return !visible || child || minimized || cloaked || shellWindow;
    }
};

[[nodiscard]] bool IsShellWindow(std::wstring_view className) noexcept;

/// 只依赖快照。按 HWND 替换贡献，整帧结束后再发布，避免跨屏移动的中间态。
class ShellAggregator
{
  public:
    void Reset(std::vector<MonitorInfo> monitors);
    void ReplaceWindows(ShellAggregator&& fresh) noexcept;
    [[nodiscard]] bool SameLayout(const std::vector<MonitorInfo>& monitors) const noexcept;
    void Update(HWND hwnd, const WindowSnapshot& window);
    void Remove(HWND hwnd);
    [[nodiscard]] bool WasMaximized(HWND hwnd) const noexcept;
    [[nodiscard]] bool HasContribution(HWND hwnd) const noexcept;
    [[nodiscard]] bool CanIgnoreMove(HWND hwnd, const RECT& rect, std::wstring_view className) const noexcept;
    [[nodiscard]] ShellStateDiff Commit();
    [[nodiscard]] const ShellState& Current() const noexcept
    {
        return m_state;
    }

  private:
    struct Windows
    {
        std::unordered_set<HWND> maximized;
        std::unordered_set<HWND> fullscreen;
        std::unordered_set<HWND> start;
        std::unordered_set<HWND> search;
        std::unordered_set<HWND> taskView;

        void Set(HWND hwnd, const MonitorShellState& flags);
        [[nodiscard]] MonitorShellState Read(HMONITOR monitor) const noexcept;
    };

    std::vector<MonitorInfo> m_layout;
    std::vector<Windows> m_windows;
    ShellState m_state;
};
} // namespace gp::engine::shell::detail
