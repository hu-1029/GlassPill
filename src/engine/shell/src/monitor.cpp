#include <gp/engine/shell/monitor.h>

#include <shellscalingapi.h>

namespace gp::engine::shell
{

namespace
{

BOOL CALLBACK EnumMonitorsProc(HMONITOR hMonitor, HDC /*hdc*/, LPRECT /*clipRect*/, LPARAM lParam) noexcept
{
    auto* monitors = reinterpret_cast<std::vector<MonitorInfo>*>(lParam);
    if (monitors == nullptr || hMonitor == nullptr)
    {
        return TRUE;
    }

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (::GetMonitorInfoW(hMonitor, &mi) == FALSE)
    {
        return TRUE;
    }

    UINT dpiX = USER_DEFAULT_SCREEN_DPI;
    UINT dpiY = USER_DEFAULT_SCREEN_DPI;
    if (FAILED(::GetDpiForMonitor(hMonitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX == 0U)
    {
        dpiX = USER_DEFAULT_SCREEN_DPI;
    }

    try
    {
        monitors->push_back(MonitorInfo{
            hMonitor,
            mi.rcMonitor,
            mi.rcWork,
            dpiX,
            (mi.dwFlags & MONITORINFOF_PRIMARY) != 0U,
        });
    }
    catch (...)
    {
        return FALSE;
    }

    return TRUE;
}

} // namespace

std::vector<MonitorInfo> EnumerateMonitors() noexcept
{
    std::vector<MonitorInfo> monitors;
    (void)::EnumDisplayMonitors(nullptr, nullptr, &EnumMonitorsProc, reinterpret_cast<LPARAM>(&monitors));
    return monitors;
}

MonitorInfo* FindMonitor(std::vector<MonitorInfo>& monitors, HMONITOR handle) noexcept
{
    if (handle == nullptr)
    {
        return nullptr;
    }

    for (MonitorInfo& info : monitors)
    {
        if (info.handle == handle)
        {
            return &info;
        }
    }
    return nullptr;
}

const MonitorInfo* FindMonitor(const std::vector<MonitorInfo>& monitors, HMONITOR handle) noexcept
{
    if (handle == nullptr)
    {
        return nullptr;
    }

    for (const MonitorInfo& info : monitors)
    {
        if (info.handle == handle)
        {
            return &info;
        }
    }
    return nullptr;
}

MonitorInfo* FindMonitorForWindow(std::vector<MonitorInfo>& monitors, HWND hwnd) noexcept
{
    if (hwnd == nullptr)
    {
        return nullptr;
    }

    const HMONITOR handle = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    return FindMonitor(monitors, handle);
}

const MonitorInfo* FindMonitorForWindow(const std::vector<MonitorInfo>& monitors, HWND hwnd) noexcept
{
    if (hwnd == nullptr)
    {
        return nullptr;
    }

    const HMONITOR handle = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    return FindMonitor(monitors, handle);
}

MonitorInfo* FindPrimaryMonitor(std::vector<MonitorInfo>& monitors) noexcept
{
    for (MonitorInfo& info : monitors)
    {
        if (info.primary)
        {
            return &info;
        }
    }
    return nullptr;
}

const MonitorInfo* FindPrimaryMonitor(const std::vector<MonitorInfo>& monitors) noexcept
{
    for (const MonitorInfo& info : monitors)
    {
        if (info.primary)
        {
            return &info;
        }
    }
    return nullptr;
}

} // namespace gp::engine::shell
