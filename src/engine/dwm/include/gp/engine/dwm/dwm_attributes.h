#pragma once

// DWM 公开窗口属性接口（DwmSetWindowAttribute / DwmGetWindowAttribute）的类型安全封装。

#include <gp/base/core/win32.h>

#include <dwmapi.h>

namespace gp::engine::dwm
{

/// 设置窗口系统背景材质（DWMWA_SYSTEMBACKDROP_TYPE，适用于 Windows 11 22H2 及以上）。
/// 失败行为：hwnd 为空返回 E_INVALIDARG；否则直接透传 DwmSetWindowAttribute 的 HRESULT；永不抛异常。
[[nodiscard]] HRESULT SetSystemBackdrop(HWND hwnd, DWM_SYSTEMBACKDROP_TYPE backdropType) noexcept;

/// 设置窗口边框颜色（DWMWA_BORDER_COLOR；可传入 RGB(...)、DWMWA_COLOR_NONE 或 DWMWA_COLOR_DEFAULT）。
/// 失败行为：hwnd 为空返回 E_INVALIDARG；否则直接透传 DwmSetWindowAttribute 的 HRESULT；永不抛异常。
[[nodiscard]] HRESULT SetBorderColor(HWND hwnd, COLORREF color) noexcept;

/// 设置窗口圆角偏好（DWMWA_WINDOW_CORNER_PREFERENCE）。
/// 失败行为：hwnd 为空返回 E_INVALIDARG；否则直接透传 DwmSetWindowAttribute 的 HRESULT；永不抛异常。
[[nodiscard]] HRESULT SetCornerPreference(HWND hwnd, DWM_WINDOW_CORNER_PREFERENCE preference) noexcept;

/// 设置窗口沉浸式深色模式标志（DWMWA_USE_IMMERSIVE_DARK_MODE）。
/// 失败行为：hwnd 为空返回 E_INVALIDARG；否则直接透传 DwmSetWindowAttribute 的 HRESULT；永不抛异常。
[[nodiscard]] HRESULT SetDarkMode(HWND hwnd, bool enabled) noexcept;

/// 查询窗口当前是否处于 DWM 隐藏（Cloaked）状态（DWMWA_CLOAKED）。
/// 失败行为：hwnd 为空或系统调用失败时安全返回 false；永不抛异常。
[[nodiscard]] bool IsCloaked(HWND hwnd) noexcept;

} // namespace gp::engine::dwm
