#include <gp/base/core/strings.h>
#include <gp/base/os/process.h>
#include <gp/engine/shell/shell_surfaces.h>

#include "process_name_cache.h"
#include "window_query.h"

#include <array>
#include <dwmapi.h>
#include <string>

namespace gp::engine::shell
{

namespace
{

// 26300.9974 已核对 SearchHost/CoreWindow 和 explorer/XamlExplorerHostIslandWindow。
// 开始与搜索在该基线中共享前台身份，不能复制 Search 规则冒充 Start 已校准；其余规则待补采。
constexpr std::array<SurfaceWindowRule, 8> kDefaultRules = {{
    SurfaceWindowRule{ShellSurface::StartMenu, L"StartMenuExperienceHost.exe", L"Windows.UI.Core.CoreWindow", L""},
    SurfaceWindowRule{ShellSurface::Search, L"SearchHost.exe", L"Windows.UI.Core.CoreWindow", L""},
    SurfaceWindowRule{ShellSurface::Search, L"SearchApp.exe", L"Windows.UI.Core.CoreWindow", L""},
    SurfaceWindowRule{ShellSurface::TaskView, L"explorer.exe", L"XamlExplorerHostIslandWindow", L""},
    SurfaceWindowRule{ShellSurface::TaskView, L"explorer.exe", L"MultitaskingViewFrame", L""},
    SurfaceWindowRule{ShellSurface::ActionCenter, L"ShellExperienceHost.exe", L"Windows.UI.Core.CoreWindow", L""},
    SurfaceWindowRule{ShellSurface::Widgets, L"Widgets.exe", L"Windows.UI.Core.CoreWindow", L""},
    SurfaceWindowRule{ShellSurface::Widgets, L"Widgets.exe", L"ApplicationFrameWindow", L""},
}};

struct SurfaceVisibilityQuery
{
    ShellSurface surface = ShellSurface::StartMenu;
    bool visible = false;
};

BOOL CALLBACK EnumSurfaceVisibilityProc(HWND hwnd, LPARAM lParam) noexcept
{
    auto* query = reinterpret_cast<SurfaceVisibilityQuery*>(lParam);
    if (query == nullptr || hwnd == nullptr)
    {
        return TRUE;
    }

    // 先做最廉价的可见性过滤，再做类名与进程名匹配，最后检查 DWM Cloak 状态。
    if (::IsWindowVisible(hwnd) == FALSE)
    {
        return TRUE;
    }

    if (!IsSurfaceWindow(hwnd, query->surface))
    {
        return TRUE;
    }

    if (detail::IsWindowCloaked(hwnd))
    {
        return TRUE;
    }

    query->visible = true;
    return FALSE;
}

} // namespace

bool detail::IsWindowCloaked(HWND hwnd) noexcept
{
    DWORD cloaked = 0U;
    const HRESULT hr = ::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    return SUCCEEDED(hr) && cloaked != 0U;
}

std::span<const SurfaceWindowRule> DefaultSurfaceWindowRules() noexcept
{
    return kDefaultRules;
}

bool MatchesSurfaceRule(const WindowIdentity& window, const SurfaceWindowRule& rule) noexcept
{
    if (!rule.processName.empty() && !base::core::EqualsIgnoreCase(window.processName, rule.processName))
    {
        return false;
    }

    if (!rule.className.empty() && !base::core::EqualsIgnoreCase(window.className, rule.className))
    {
        return false;
    }

    if (!rule.windowTitle.empty() && !base::core::EqualsIgnoreCase(window.windowTitle, rule.windowTitle))
    {
        return false;
    }

    return true;
}

bool MatchesSurface(const WindowIdentity& window, ShellSurface surface,
                    std::span<const SurfaceWindowRule> rules) noexcept
{
    for (const SurfaceWindowRule& rule : rules)
    {
        if (rule.surface == surface && MatchesSurfaceRule(window, rule))
        {
            return true;
        }
    }
    return false;
}

std::optional<ShellSurface> IdentifySurface(const WindowIdentity& window,
                                            std::span<const SurfaceWindowRule> rules) noexcept
{
    for (const SurfaceWindowRule& rule : rules)
    {
        if (MatchesSurfaceRule(window, rule))
        {
            return rule.surface;
        }
    }
    return std::nullopt;
}

bool IsSurfaceWindow(HWND hwnd, ShellSurface surface) noexcept
{
    if (hwnd == nullptr)
    {
        return false;
    }

    wchar_t classBuf[256]{};
    const int classLen = ::GetClassNameW(hwnd, classBuf, static_cast<int>(std::size(classBuf)));
    if (classLen <= 0)
    {
        return false;
    }
    const std::wstring_view className(classBuf, static_cast<size_t>(classLen));
    return detail::QuerySurface(hwnd, className, surface).has_value();
}

std::optional<ShellSurface> detail::QuerySurface(HWND hwnd, std::wstring_view className,
                                                 std::optional<ShellSurface> filter) noexcept
{
    const auto rules = DefaultSurfaceWindowRules();

    // 极早期按类名短路过滤，避免对大量无关窗口查询进程名或标题。
    bool classCandidate = false;
    bool needTitle = false;
    for (const SurfaceWindowRule& rule : rules)
    {
        if (filter && rule.surface != *filter)
        {
            continue;
        }
        if (rule.className.empty() || base::core::EqualsIgnoreCase(className, rule.className))
        {
            classCandidate = true;
            if (!rule.windowTitle.empty())
            {
                needTitle = true;
            }
        }
    }

    if (!classCandidate)
    {
        return std::nullopt;
    }

    const DWORD pid = base::os::GetWindowProcessId(hwnd);
    const std::wstring processName = detail::GetCachedProcessName(pid);

    wchar_t titleBuf[256]{};
    std::wstring_view windowTitle;
    if (needTitle)
    {
        const int titleLen = ::GetWindowTextW(hwnd, titleBuf, static_cast<int>(std::size(titleBuf)));
        if (titleLen > 0)
        {
            windowTitle = std::wstring_view(titleBuf, static_cast<size_t>(titleLen));
        }
    }

    const WindowIdentity window{processName, className, windowTitle};
    if (filter)
    {
        return MatchesSurface(window, *filter, rules) ? filter : std::nullopt;
    }
    return IdentifySurface(window, rules);
}

bool IsSurfaceVisible(ShellSurface surface) noexcept
{
    SurfaceVisibilityQuery query{surface, false};
    (void)::EnumWindows(&EnumSurfaceVisibilityProc, reinterpret_cast<LPARAM>(&query));
    // 26300 实测部分浮层不出现在常规顶层枚举中；仍须通过相同的进程、类名、可见性与 cloak 检查。
    if (!query.visible)
    {
        (void)EnumSurfaceVisibilityProc(::GetForegroundWindow(), reinterpret_cast<LPARAM>(&query));
    }
    return query.visible;
}

} // namespace gp::engine::shell
