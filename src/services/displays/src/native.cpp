#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/os/os_info.h>

#include "normalize.h"

#include <wil/resource.h>
#include <wil/result.h>

#include <algorithm>
#include <cwchar>
#include <setupapi.h>
#include <shellscalingapi.h>
#include <vector>

namespace gp::services::displays
{
namespace
{
using namespace ipc;
using base::core::HResultFromLastError;

gp::Result<uint64_t> ReadIdentity(PCWSTR path) noexcept
{
    if (!path[0])
        return gp::Fail(kDisplayUnsupported);
    auto devices = SetupDiCreateDeviceInfoList(nullptr, nullptr);
    if (devices == INVALID_HANDLE_VALUE)
        return gp::Fail(HResultFromLastError());
    const auto cleanup = base::core::MakeScopeExit([devices]() noexcept { SetupDiDestroyDeviceInfoList(devices); });
    SP_DEVICE_INTERFACE_DATA iface{};
    iface.cbSize = sizeof(iface);
    if (!SetupDiOpenDeviceInterfaceW(devices, path, 0, &iface))
        return gp::Fail(HResultFromLastError());
    SP_DEVINFO_DATA info{};
    info.cbSize = sizeof(info);
    DWORD bytes = 0;
    // 请求所需长度的同时获取设备实例，不解析或保存系统设备路径。
    if (!SetupDiGetDeviceInterfaceDetailW(devices, &iface, nullptr, 0, &bytes, &info) &&
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return gp::Fail(HResultFromLastError());
    HKEY raw = SetupDiOpenDevRegKey(devices, &info, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_QUERY_VALUE);
    if (raw == INVALID_HANDLE_VALUE)
        return gp::Fail(HResultFromLastError());
    wil::unique_hkey key(raw);
    std::array<uint8_t, 4096> data{};
    bytes = static_cast<DWORD>(data.size());
    const auto error = RegGetValueW(key.get(), nullptr, L"EDID", RRF_RT_REG_BINARY, nullptr, data.data(), &bytes);
    if (error == ERROR_FILE_NOT_FOUND)
        return gp::Fail(kDisplayUnsupported);
    if (error != ERROR_SUCCESS)
        return gp::Fail(HRESULT_FROM_WIN32(error));
    return detail::DeviceKey(std::span(data).first(bytes));
}

DisplayRect Pixels(RECT r) noexcept
{
    return {r.left, r.top, r.right, r.bottom};
}

struct Surfaces
{
    std::array<DisplayTarget, 32> items{};
    size_t count = 0;
    HRESULT status = S_OK;
};

BOOL CALLBACK Collect(HMONITOR handle, HDC, LPRECT, LPARAM param) noexcept
{
    auto& surfaces = *reinterpret_cast<Surfaces*>(param);
    if (surfaces.count == surfaces.items.size())
    {
        surfaces.status = kDisplayUnsupported;
        return FALSE;
    }
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(handle, &info))
    {
        surfaces.status = HResultFromLastError();
        return FALSE;
    }
    auto& item = surfaces.items[surfaces.count++];
    UINT x = 0, y = 0;
    surfaces.status = GetDpiForMonitor(handle, MDT_EFFECTIVE_DPI, &x, &y);
    if (FAILED(surfaces.status))
        return FALSE;
    if (!x || x != y)
    {
        surfaces.status = kDisplayUnsupported;
        return FALSE;
    }
    item.dpi = x;
    item.bounds = Pixels(info.rcMonitor);
    item.work = Pixels(info.rcWork);
    item.primary = info.dwFlags & MONITORINFOF_PRIMARY;
    if (!std::wmemchr(info.szDevice, L'\0', CCHDEVICENAME))
    {
        surfaces.status = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        return FALSE;
    }
    std::copy_n(info.szDevice, std::wcslen(info.szDevice), item.source);
    return TRUE;
}

HRESULT Query(std::vector<DISPLAYCONFIG_PATH_INFO>& paths)
{
    constexpr UINT32 flags = QDC_ONLY_ACTIVE_PATHS;
    UINT32 count = 0, modes = 0;
    auto status = GetDisplayConfigBufferSizes(flags, &count, &modes);
    if (status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(status);
    if (!count || !modes)
        return kDisplayStale;
    paths.resize(count);
    std::vector<DISPLAYCONFIG_MODE_INFO> buffer(modes);
    status = QueryDisplayConfig(flags, &count, paths.data(), &modes, buffer.data(), nullptr);
    if (status == ERROR_INSUFFICIENT_BUFFER)
        return kDisplayStale;
    if (status != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(status);
    paths.resize(count);
    return count ? S_OK : kDisplayStale;
}

template <class T, class P> HRESULT DeviceName(T& name, DISPLAYCONFIG_DEVICE_INFO_TYPE type, const P& path)
{
    name.header = {type, sizeof(T), path.adapterId, path.id};
    return HRESULT_FROM_WIN32(DisplayConfigGetDeviceInfo(&name.header));
}

HRESULT Sample(DisplaySnapshot& result)
{
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    RETURN_IF_FAILED(Query(paths));
    if (paths.size() > result.targets.size())
        return kDisplayUnsupported;
    Surfaces surfaces;
    if (!EnumDisplayMonitors(nullptr, nullptr, Collect, reinterpret_cast<LPARAM>(&surfaces)))
        return FAILED(surfaces.status) ? surfaces.status : HResultFromLastError();
    RETURN_IF_FAILED(surfaces.status);
    std::array<bool, 32> used{};
    for (const auto& path : paths)
    {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        RETURN_IF_FAILED(DeviceName(source, DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, path.sourceInfo));
        if (!std::wmemchr(source.viewGdiDeviceName, L'\0', CCHDEVICENAME))
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        size_t index = 0;
        while (index < surfaces.count && _wcsicmp(surfaces.items[index].source, source.viewGdiDeviceName) != 0)
            ++index;
        if (index == surfaces.count)
            return kDisplayStale;
        used[index] = true;
        auto& t = result.targets[result.count++];
        t = surfaces.items[index];
        const auto& target = path.targetInfo;
        if (target.rotation < DISPLAYCONFIG_ROTATION_IDENTITY || target.rotation > DISPLAYCONFIG_ROTATION_ROTATE270)
            return kDisplayUnsupported;
        t.rotation = (static_cast<uint32_t>(target.rotation) - 1U) * 90U;
        t.refreshNumerator = target.refreshRate.Numerator;
        t.refreshDenominator = target.refreshRate.Denominator;
        if (!t.refreshNumerator || !t.refreshDenominator)
            return kDisplayUnsupported;
        DISPLAYCONFIG_TARGET_DEVICE_NAME name{};
        t.identity = DeviceName(name, DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, target);
        if (SUCCEEDED(t.identity))
        {
            const auto key = ReadIdentity(name.monitorDevicePath);
            t.identity = key.Error();
            if (key)
                t.key = key.Value();
        }
    }
    if (static_cast<size_t>(std::count(used.begin(), used.end(), true)) != surfaces.count)
        return kDisplayStale;
    return S_OK;
}
} // namespace

ipc::DisplaySnapshot detail::CaptureDesktop(ipc::DisplayEpoch epoch) noexcept
{
    ipc::DisplaySnapshot result{};
    result.epoch = epoch;
    const auto os = base::os::QueryOsInfo();
    if (!os)
    {
        result.status = os.Error();
        return result;
    }
    result.build = os.Value().build;
    result.revision = os.Value().ubr;
    result.architecture = os.Value().nativeMachine;
    if (os.Value().isServer || result.build < 22621)
    {
        result.status = ipc::kDisplayUnsupported;
        return result;
    }
    const auto previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!previous)
    {
        result.status = base::core::HResultFromLastError();
        return result;
    }
    const auto restore = base::core::MakeScopeExit([previous]() noexcept { SetThreadDpiAwarenessContext(previous); });
    try
    {
        for (unsigned attempt = 0; attempt < 3; ++attempt)
        {
            result.count = 0;
            result.targets = {};
            result.status = Sample(result);
            if (result.status != ipc::kDisplayStale)
                break;
        }
    }
    catch (...)
    {
        result.status = wil::ResultFromCaughtException();
    }
    if (FAILED(result.status))
    {
        result.targets = {};
        result.count = 0;
    }
    return result;
}
} // namespace gp::services::displays
