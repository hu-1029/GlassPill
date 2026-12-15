#include <gp/base/core/strings.h>
#include <gp/base/os/process.h>
#include <gp/engine/shell/taskbar_locator.h>

#include "process_name_cache.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>

namespace gp::engine::shell
{

namespace
{

struct TaskbarEnumContext
{
    DWORD shellPid = 0U;
    DWORD currentPid = 0U;
    bool currentIsExplorer = false;
    std::vector<TaskbarWindow> results;
};

[[nodiscard]] bool IsOwnedByShellProcess(HWND hwnd, const TaskbarEnumContext& ctx) noexcept
{
    const DWORD pid = base::os::GetWindowProcessId(hwnd);
    if (pid == 0U)
    {
        return false;
    }

    if (ctx.shellPid != 0U && pid == ctx.shellPid)
    {
        return true;
    }

    if (ctx.currentIsExplorer && pid == ctx.currentPid)
    {
        return true;
    }

    const std::wstring processName = detail::GetCachedProcessName(pid);
    return base::core::EqualsIgnoreCase(processName, L"explorer.exe");
}

BOOL CALLBACK EnumTaskbarsProc(HWND hwnd, LPARAM lParam) noexcept
{
    auto* ctx = reinterpret_cast<TaskbarEnumContext*>(lParam);
    if (ctx == nullptr || hwnd == nullptr)
    {
        return TRUE;
    }

    wchar_t classBuf[128]{};
    const int classLen = ::GetClassNameW(hwnd, classBuf, static_cast<int>(std::size(classBuf)));
    if (classLen <= 0)
    {
        return TRUE;
    }

    const std::wstring_view className(classBuf, static_cast<size_t>(classLen));
    const bool isPrimary = base::core::EqualsIgnoreCase(className, kPrimaryTaskbarClass);
    const bool isSecondary = !isPrimary && base::core::EqualsIgnoreCase(className, kSecondaryTaskbarClass);
    if (!isPrimary && !isSecondary)
    {
        return TRUE;
    }

    if (!IsOwnedByShellProcess(hwnd, *ctx))
    {
        return TRUE;
    }

    RECT rect{};
    (void)::GetWindowRect(hwnd, &rect);

    const HMONITOR monitor = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    UINT edge = ABE_BOTTOM;
    if (monitor != nullptr)
    {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (::GetMonitorInfoW(monitor, &mi) != FALSE)
        {
            edge = DeduceTaskbarEdge(rect, mi.rcMonitor);
        }
    }

    try
    {
        ctx->results.push_back(TaskbarWindow{hwnd, monitor, isPrimary, rect, edge});
    }
    catch (...)
    {
        return FALSE;
    }

    return TRUE;
}

struct XamlChildSearchContext
{
    HWND bestHwnd = nullptr;
    size_t bestPriority = kXamlHostChildClasses.size();
};

BOOL CALLBACK EnumXamlHostChildProc(HWND hwnd, LPARAM lParam) noexcept
{
    auto* ctx = reinterpret_cast<XamlChildSearchContext*>(lParam);
    if (ctx == nullptr || hwnd == nullptr)
    {
        return TRUE;
    }

    wchar_t classBuf[256]{};
    const int classLen = ::GetClassNameW(hwnd, classBuf, static_cast<int>(std::size(classBuf)));
    if (classLen <= 0)
    {
        return TRUE;
    }

    const std::wstring_view className(classBuf, static_cast<size_t>(classLen));
    for (size_t i = 0U; i < ctx->bestPriority; ++i)
    {
        if (base::core::EqualsIgnoreCase(className, kXamlHostChildClasses[i]))
        {
            ctx->bestHwnd = hwnd;
            ctx->bestPriority = i;
            if (i == 0U)
            {
                return FALSE;
            }
            break;
        }
    }

    return TRUE;
}

[[nodiscard]] bool TaskbarPrimaryFirst(const TaskbarWindow& lhs, const TaskbarWindow& rhs) noexcept
{
    return lhs.primary && !rhs.primary;
}

} // namespace

UINT DeduceTaskbarEdge(const RECT& taskbarRect, const RECT& monitorRect) noexcept
{
    const int64_t width = static_cast<int64_t>(taskbarRect.right) - static_cast<int64_t>(taskbarRect.left);
    const int64_t height = static_cast<int64_t>(taskbarRect.bottom) - static_cast<int64_t>(taskbarRect.top);
    if (width <= 0 && height <= 0)
    {
        return ABE_BOTTOM;
    }

    if (width >= height)
    {
        const int64_t topDist = std::abs(static_cast<int64_t>(taskbarRect.top) - static_cast<int64_t>(monitorRect.top));
        const int64_t bottomDist =
            std::abs(static_cast<int64_t>(monitorRect.bottom) - static_cast<int64_t>(taskbarRect.bottom));
        return (topDist < bottomDist) ? ABE_TOP : ABE_BOTTOM;
    }

    const int64_t leftDist = std::abs(static_cast<int64_t>(taskbarRect.left) - static_cast<int64_t>(monitorRect.left));
    const int64_t rightDist =
        std::abs(static_cast<int64_t>(monitorRect.right) - static_cast<int64_t>(taskbarRect.right));
    return (leftDist < rightDist) ? ABE_LEFT : ABE_RIGHT;
}

std::vector<TaskbarWindow> EnumerateTaskbars() noexcept
{
    TaskbarEnumContext ctx{};
    if (const HWND shellWnd = ::GetShellWindow(); shellWnd != nullptr)
    {
        ctx.shellPid = base::os::GetWindowProcessId(shellWnd);
    }
    ctx.currentPid = ::GetCurrentProcessId();
    const std::wstring currentProcessName = detail::GetCachedProcessName(ctx.currentPid);
    ctx.currentIsExplorer = base::core::EqualsIgnoreCase(currentProcessName, L"explorer.exe");

    (void)::EnumWindows(&EnumTaskbarsProc, reinterpret_cast<LPARAM>(&ctx));

    // 主任务栏优先排在前面，保证多屏结果顺序稳定。
    std::stable_sort(ctx.results.begin(), ctx.results.end(), &TaskbarPrimaryFirst);
    return ctx.results;
}

HWND FindTaskbarForMonitor(HMONITOR monitor) noexcept
{
    if (monitor == nullptr)
    {
        return nullptr;
    }

    const std::vector<TaskbarWindow> taskbars = EnumerateTaskbars();
    for (const TaskbarWindow& taskbar : taskbars)
    {
        if (taskbar.monitor == monitor)
        {
            return taskbar.hwnd;
        }
    }
    return nullptr;
}

HWND FindXamlHostChild(HWND taskbar) noexcept
{
    if (taskbar == nullptr)
    {
        return nullptr;
    }

    XamlChildSearchContext ctx{};
    (void)::EnumChildWindows(taskbar, &EnumXamlHostChildProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.bestHwnd;
}

[[nodiscard]] bool TaskbarPrimaryFirst(const TaskbarWindow& lhs, const TaskbarWindow& rhs) noexcept
{
    return lhs.primary && !rhs.primary;
}

} // namespace gp::engine::shell
