#pragma once

// Windows Shell 浮层界面（开始菜单、搜索、任务视图、操作中心、小组件）的规则表与窗口识别接口。

#include <gp/base/core/win32.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace gp::engine::shell
{

/// 需要感知显隐状态的 Windows Shell 界面类型枚举。
enum class ShellSurface : uint32_t
{
    StartMenu = 0U,
    Search = 1U,
    TaskView = 2U,
    ActionCenter = 3U,
    Widgets = 4U,
};

/// 单条 Shell 界面窗口识别规则（集中维护，随系统版本变化时统一校准）。
struct SurfaceWindowRule
{
    ShellSurface surface = ShellSurface::StartMenu;
    /// 窗口所属进程文件名（如 L"StartMenuExperienceHost.exe"，忽略大小写；为空时不限进程）。
    std::wstring_view processName;
    /// 窗口类名（忽略大小写；为空时不限类名）。
    std::wstring_view className;
    /// 可选窗口标题过滤（为空时忽略标题，非空时按忽略大小写全等匹配）。
    std::wstring_view windowTitle;
};

/// 窗口身份信息只读快照，用于将纯逻辑规则匹配与真实 Win32 窗口查询解耦（便于离线单元测试）。
struct WindowIdentity
{
    std::wstring_view processName;
    std::wstring_view className;
    std::wstring_view windowTitle;
};

/// 返回内置的 Shell 界面窗口识别规则表（集中维护，待 B11 校准）；永不失败。
[[nodiscard]] std::span<const SurfaceWindowRule> DefaultSurfaceWindowRules() noexcept;

/// 判断窗口身份快照是否命中单条规则；永不抛异常。
[[nodiscard]] bool MatchesSurfaceRule(const WindowIdentity& window, const SurfaceWindowRule& rule) noexcept;

/// 判断窗口身份快照是否属于指定的 ShellSurface（匹配给定规则表中对应 surface 的任意一条规则）；永不抛异常。
[[nodiscard]] bool MatchesSurface(const WindowIdentity& window, ShellSurface surface,
                                  std::span<const SurfaceWindowRule> rules = DefaultSurfaceWindowRules()) noexcept;

/// 按规则表顺序识别窗口身份快照对应的 ShellSurface；未命中返回 std::nullopt；永不抛异常。
[[nodiscard]] std::optional<ShellSurface> IdentifySurface(
    const WindowIdentity& window, std::span<const SurfaceWindowRule> rules = DefaultSurfaceWindowRules()) noexcept;

/// 判断真实窗口句柄是否为指定的 Shell 界面窗口（内部缓存 PID -> 进程名，避免重复打开进程）；永不抛异常。
[[nodiscard]] bool IsSurfaceWindow(HWND hwnd, ShellSurface surface) noexcept;

/// 判断指定的 Shell 界面当前是否处于可见状态（存在匹配窗口、IsWindowVisible 为真且未被 DWM cloak）；永不抛异常。
[[nodiscard]] bool IsSurfaceVisible(ShellSurface surface) noexcept;

} // namespace gp::engine::shell
