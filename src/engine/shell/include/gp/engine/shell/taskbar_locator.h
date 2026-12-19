#pragma once

// 主副屏任务栏窗口定位及任务栏内 XAML 宿主子窗口查找接口（零轮询）。

#include <gp/base/core/win32.h>

#include <array>
#include <shellapi.h>
#include <string_view>
#include <vector>

namespace gp::engine::shell
{

/// 主显示器任务栏窗口类名。
inline constexpr std::wstring_view kPrimaryTaskbarClass = L"Shell_TrayWnd";

/// 副显示器任务栏窗口类名。
inline constexpr std::wstring_view kSecondaryTaskbarClass = L"Shell_SecondaryTrayWnd";

/// 任务栏内承载 XAML Islands 的子窗口类名候选表（按匹配优先级排列）。
/// 26300.9974 单屏实测为 Bridge → InputSite，维持外层 Bridge 优先；其他 Build / 副屏待补采。
inline constexpr std::array<std::wstring_view, 2> kXamlHostChildClasses = {
    L"Windows.UI.Composition.DesktopWindowContentBridge",
    L"Windows.UI.Input.InputSite.WindowClass",
};

/// 单个任务栏窗口的句柄、所属显示器、主副屏标志、屏幕矩形与停靠边信息。
struct TaskbarWindow
{
    HWND hwnd = nullptr;
    HMONITOR monitor = nullptr;
    bool primary = false;
    RECT rect{};
    /// 任务栏停靠边（ABE_LEFT / ABE_TOP / ABE_RIGHT / ABE_BOTTOM）。
    UINT edge = ABE_BOTTOM;
};

/// 枚举当前系统中所有属于 Shell 进程（explorer.exe）的主屏与副屏任务栏窗口。
/// 失败行为：无任务栏（如无桌面 Shell 的 Windows Server）或内存不足时安全返回空向量；永不抛异常。
[[nodiscard]] std::vector<TaskbarWindow> EnumerateTaskbars() noexcept;

/// 查找指定显示器对应的任务栏窗口句柄；未找到或 monitor 为空时返回 nullptr；永不抛异常。
[[nodiscard]] HWND FindTaskbarForMonitor(HMONITOR monitor) noexcept;

/// 在指定任务栏窗口的子树中按 kXamlHostChildClasses 优先级查找承载 XAML 的子窗口句柄。
/// 失败行为：taskbar 为空或未找到匹配子窗口时返回 nullptr；永不抛异常。
[[nodiscard]] HWND FindXamlHostChild(HWND taskbar) noexcept;

/// 根据任务栏屏幕矩形与其所属显示器矩形推导停靠边（ABE_LEFT / ABE_TOP / ABE_RIGHT / ABE_BOTTOM）。
/// 纯几何计算，不向任务栏发送同步消息；永不抛异常。
[[nodiscard]] UINT DeduceTaskbarEdge(const RECT& taskbarRect, const RECT& monitorRect) noexcept;

} // namespace gp::engine::shell
