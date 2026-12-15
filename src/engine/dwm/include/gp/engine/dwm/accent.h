#pragma once

// DWM 未公开窗口合成属性（SetWindowCompositionAttribute / ACCENT_POLICY）的类型安全封装。
// 仅负责如何应用策略与暴露挂钩所需 ABI 类型，不涉及何时应用或策略决策。

#include <gp/base/core/win32.h>

#include <cstdint>
#include <type_traits>

namespace gp::engine::dwm
{

/// ACCENT_POLICY 对应的窗口背景合成状态枚举（底层值与系统 ABI 保持严格一致）。
enum class AccentState : int32_t
{
    Disabled = 0,
    Gradient = 1,
    TransparentGradient = 2,
    BlurBehind = 3,
    AcrylicBlurBehind = 4,
    HostBackdrop = 5,
    InvalidState = 6,
};

/// ACCENT_POLICY::flags 标志位：启用 gradientColor 覆盖系统主题色（Windows DWM 约定值 0x2）。
inline constexpr uint32_t kAccentFlagUseGradientColor = 0x2U;

/// SetWindowCompositionAttribute 对应的属性编号（WCA_ACCENT_POLICY = 19）。
inline constexpr DWORD kWcaAccentPolicy = 19U;

/// 与系统未公开结构体 ACCENT_POLICY 二进制布局完全一致的窗口特效策略。
struct AccentPolicy
{
    AccentState state = AccentState::Disabled;
    uint32_t flags = 0U;
    /// AABBGGRR 字节序颜色值（高字节为 Alpha，低字节为 Red）。
    uint32_t gradientColor = 0U;
    uint32_t animationId = 0U;

    /// 判断两个策略是否逐字段完全一致；永不失败。
    [[nodiscard]] constexpr bool operator==(const AccentPolicy&) const noexcept = default;
};

static_assert(sizeof(AccentPolicy) == 16U, "AccentPolicy 必须与系统 ACCENT_POLICY 保持 16 字节二进制布局一致。");
static_assert(std::is_standard_layout_v<AccentPolicy>, "AccentPolicy 必须为标准布局类型。");
static_assert(std::is_trivially_copyable_v<AccentPolicy>, "AccentPolicy 必须可平凡拷贝。");

/// user32!SetWindowCompositionAttribute 的未公开参数结构体（导出供挂钩模块复用，ABI 与系统一致）。
struct WINDOWCOMPOSITIONATTRIBDATA
{
    DWORD Attrib = 0U;
    PVOID pvData = nullptr;
    SIZE_T cbData = 0U;
};

static_assert(std::is_standard_layout_v<WINDOWCOMPOSITIONATTRIBDATA>,
              "WINDOWCOMPOSITIONATTRIBDATA 必须为标准布局类型。");

/// user32!SetWindowCompositionAttribute 函数指针签名（导出供透明任务栏模块挂钩使用）。
using PfnSetWindowCompositionAttribute = BOOL(WINAPI*)(HWND, WINDOWCOMPOSITIONATTRIBDATA*);

/// 解析并缓存 user32!SetWindowCompositionAttribute 函数地址。
/// 失败行为：若当前系统不存在该导出或无法获取 user32 模块句柄，返回 nullptr；线程安全，永不抛异常。
[[nodiscard]] PfnSetWindowCompositionAttribute GetSetWindowCompositionAttribute() noexcept;

/// 对指定窗口应用 ACCENT_POLICY 合成策略。
/// 失败行为：hwnd 为空返回 E_INVALIDARG；API 不存在返回 HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND)；
///           系统调用失败时将 GetLastError() 转为失败 HRESULT；永不抛异常。
[[nodiscard]] HRESULT SetAccentPolicy(HWND hwnd, const AccentPolicy& policy) noexcept;

} // namespace gp::engine::dwm
