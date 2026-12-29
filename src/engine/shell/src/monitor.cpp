#include <gp/contracts/ids/ids.h>
#include <gp/engine/shell/monitor.h>

#include "display_binding.h"

#include <cwchar>
#include <shellscalingapi.h>

namespace gp::engine::shell
{
using namespace contracts::ipc;

namespace
{

HRESULT ReadPublished(DisplaySnapshot& snapshot) noexcept
{
    auto section = DisplaySection::OpenExisting(contracts::ids::kDisplaySnapshotName, kDisplayMagic, kDisplayVersion);
    if (!section)
        return section.Error();
    if (!section.Value().Get()->TryRead(snapshot))
        return kDisplayStale;
    return S_OK;
}

const DisplayTarget* Match(const DisplaySnapshot& snapshot, const MONITORINFOEXW& info) noexcept
{
    // 调试 CRT 可在终止符之后填充非零字节，不能用缓冲区末字判断字符串是否结束。
    if (!std::wmemchr(info.szDevice, L'\0', CCHDEVICENAME))
        return nullptr;
    const auto rect = [](RECT r) { return DisplayRect{r.left, r.top, r.right, r.bottom}; };
    for (uint32_t i = 0; i < snapshot.count; ++i)
    {
        const auto& t = snapshot.targets[i];
        if (!_wcsicmp(info.szDevice, t.source) && t.bounds == rect(info.rcMonitor) && t.work == rect(info.rcWork) &&
            t.primary == (info.dwFlags & MONITORINFOF_PRIMARY))
            return &t;
    }
    return nullptr;
}

struct Enumeration
{
    std::vector<MonitorInfo> monitors;
    DisplaySnapshot snapshot;
    bool published = false;
};

BOOL CALLBACK EnumMonitorsProc(HMONITOR hMonitor, HDC /*hdc*/, LPRECT /*clipRect*/, LPARAM lParam) noexcept
{
    auto* ctx = reinterpret_cast<Enumeration*>(lParam);
    if (ctx == nullptr || hMonitor == nullptr)
    {
        return TRUE;
    }

    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (::GetMonitorInfoW(hMonitor, &mi) == FALSE)
    {
        return TRUE;
    }

    const auto* target = ctx->published ? Match(ctx->snapshot, mi) : nullptr;
    UINT dpiX = target ? target->dpi : USER_DEFAULT_SCREEN_DPI;
    UINT dpiY = USER_DEFAULT_SCREEN_DPI;
    if (!target && (FAILED(::GetDpiForMonitor(hMonitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX == 0U))
    {
        dpiX = USER_DEFAULT_SCREEN_DPI;
    }

    try
    {
        ctx->monitors.push_back(MonitorInfo{
            hMonitor,
            mi.rcMonitor,
            mi.rcWork,
            dpiX,
            (mi.dwFlags & MONITORINFOF_PRIMARY) != 0U,
            target ? ctx->snapshot.epoch : DisplayEpoch{},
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
    Enumeration ctx{};
    ctx.published = ReadPublished(ctx.snapshot) == S_OK && ValidateDisplays(ctx.snapshot) == S_OK;
    (void)::EnumDisplayMonitors(nullptr, nullptr, &EnumMonitorsProc, reinterpret_cast<LPARAM>(&ctx));
    return std::move(ctx.monitors);
}

gp::Result<DisplayBinding> ResolveBinding(const MonitorInfo& pending) noexcept
{
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    DisplaySnapshot snapshot{};
    if (!pending.handle || !pending.epoch.generation || !GetMonitorInfoW(pending.handle, &info) ||
        ReadPublished(snapshot) != S_OK)
        return gp::Fail(kDisplayStale);
    return detail::ResolvePublishedBinding(pending, info, snapshot);
}

gp::Result<DisplayBinding> detail::ResolvePublishedBinding(const MonitorInfo& pending, const MONITORINFOEXW& info,
                                                           const DisplaySnapshot& snapshot) noexcept
{
    if (pending.epoch != snapshot.epoch || ValidateDisplays(snapshot) != S_OK)
        return gp::Fail(kDisplayStale);
    const auto* target = Match(snapshot, info);
    if (!target || pending.dpi != target->dpi || !EqualRect(&pending.rect, &info.rcMonitor) ||
        !EqualRect(&pending.work, &info.rcWork))
        return gp::Fail(kDisplayStale);
    return DisplayBinding{target->key, target->key == 0};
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
