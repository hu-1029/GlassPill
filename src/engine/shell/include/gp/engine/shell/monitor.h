#pragma once

// 显示器拓扑与 DPI 查询接口（零轮询，仅提供按需快照查询）。

#include <gp/base/core/win32.h>
#include <gp/contracts/ipc/display_snapshot.h>

#include <vector>

namespace gp::engine::shell
{

/// 单个显示器的几何区域、工作区、有效 DPI 与主屏标志快照。
struct MonitorInfo
{
    HMONITOR handle = nullptr;
    RECT rect{};
    RECT work{};
    UINT dpi = 96U;
    bool primary = false;
    contracts::ipc::DisplayEpoch epoch{};
};

struct DisplayBinding
{
    uint64_t key = 0;
    bool needsRebind = false;
};

// 在应用异步结果前重新读取当前发布，过期必须丢弃；找不到原屏只使用全局设置。
[[nodiscard]] gp::Result<DisplayBinding> ResolveBinding(const MonitorInfo& pending) noexcept;

/// 枚举当前系统全部活动显示器及其工作区与有效 DPI。
/// 失败行为：系统枚举失败或内存不足时返回已收集到的结果（可能为空）；永不抛异常。
[[nodiscard]] std::vector<MonitorInfo> EnumerateMonitors() noexcept;

/// 在已枚举的显示器列表中按 HMONITOR 查找对应条目；未找到或句柄为空时返回 nullptr；永不抛异常。
[[nodiscard]] MonitorInfo* FindMonitor(std::vector<MonitorInfo>& monitors, HMONITOR handle) noexcept;

/// 在只读显示器列表中按 HMONITOR 查找对应条目；未找到或句柄为空时返回 nullptr；永不抛异常。
[[nodiscard]] const MonitorInfo* FindMonitor(const std::vector<MonitorInfo>& monitors, HMONITOR handle) noexcept;

/// 在已枚举的显示器列表中查找指定窗口所属（或最近）的显示器条目；未找到或 hwnd 为空时返回 nullptr；永不抛异常。
[[nodiscard]] MonitorInfo* FindMonitorForWindow(std::vector<MonitorInfo>& monitors, HWND hwnd) noexcept;

/// 在只读显示器列表中查找指定窗口所属（或最近）的显示器条目；未找到或 hwnd 为空时返回 nullptr；永不抛异常。
[[nodiscard]] const MonitorInfo* FindMonitorForWindow(const std::vector<MonitorInfo>& monitors, HWND hwnd) noexcept;

/// 在已枚举的显示器列表中查找主显示器条目；未找到返回 nullptr；永不抛异常。
[[nodiscard]] MonitorInfo* FindPrimaryMonitor(std::vector<MonitorInfo>& monitors) noexcept;

/// 在只读显示器列表中查找主显示器条目；未找到返回 nullptr；永不抛异常。
[[nodiscard]] const MonitorInfo* FindPrimaryMonitor(const std::vector<MonitorInfo>& monitors) noexcept;

} // namespace gp::engine::shell
