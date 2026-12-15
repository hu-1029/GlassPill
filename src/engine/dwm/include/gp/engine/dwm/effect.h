#pragma once

// 业务无关的窗口特效描述结构（WindowEffect）及到 DWM ACCENT_POLICY 的纯映射函数。

#include <gp/base/config/value.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/engine/dwm/accent.h>
#include <gp/engine/dwm/color.h>

namespace gp::engine::dwm
{

/// 窗口背景材质效果描述（材质类型 + RGBA 色调）。
struct WindowEffect
{
    contracts::settings::TaskbarEffect type = contracts::settings::TaskbarEffect::SystemDefault;
    base::config::Color color{};

    /// 判断两个窗口效果描述是否完全一致；永不失败。
    [[nodiscard]] constexpr bool operator==(const WindowEffect&) const noexcept = default;
};

/// 将高层窗口材质效果映射为对应的 DWM AccentPolicy：
/// - Transparent -> TransparentGradient + 全透明色（0x00000000）
/// - SolidColor -> Gradient + 原始颜色
/// - Acrylic -> AcrylicBlurBehind + 经 NormalizeAcrylicColor 归一化的色调
/// - Blur -> BlurBehind + 原始颜色
/// - SystemDefault 或未知枚举值 -> Disabled
/// 永不失败。
[[nodiscard]] constexpr AccentPolicy ToAccentPolicy(const WindowEffect& effect) noexcept
{
    switch (effect.type)
    {
    case contracts::settings::TaskbarEffect::Transparent:
        return AccentPolicy{
            AccentState::TransparentGradient,
            kAccentFlagUseGradientColor,
            0U,
            0U,
        };
    case contracts::settings::TaskbarEffect::SolidColor:
        return AccentPolicy{
            AccentState::Gradient,
            kAccentFlagUseGradientColor,
            RgbaToAbgr(effect.color),
            0U,
        };
    case contracts::settings::TaskbarEffect::Acrylic:
        return AccentPolicy{
            AccentState::AcrylicBlurBehind,
            kAccentFlagUseGradientColor,
            RgbaToAbgr(NormalizeAcrylicColor(effect.color)),
            0U,
        };
    case contracts::settings::TaskbarEffect::Blur:
        return AccentPolicy{
            AccentState::BlurBehind,
            0U,
            RgbaToAbgr(effect.color),
            0U,
        };
    case contracts::settings::TaskbarEffect::SystemDefault:
    default:
        return AccentPolicy{
            AccentState::Disabled,
            0U,
            0U,
            0U,
        };
    }
}

} // namespace gp::engine::dwm
