#pragma once

// RGBA（gp::base::config::Color）与 DWM ACCENT_POLICY 所用 AABBGGRR 格式之间的无损转换，
// 以及亚克力最小透明度的归一化处理。

#include <gp/base/config/value.h>

#include <cstdint>

namespace gp::engine::dwm
{

/// 将 RGBA 颜色结构体编码为 DWM ACCENT_POLICY 使用的 0xAABBGGRR 32 位整数；永不失败。
[[nodiscard]] constexpr uint32_t RgbaToAbgr(base::config::Color color) noexcept
{
    return (static_cast<uint32_t>(color.a) << 24U) | (static_cast<uint32_t>(color.b) << 16U) |
           (static_cast<uint32_t>(color.g) << 8U) | static_cast<uint32_t>(color.r);
}

/// 将 0xAABBGGRR 格式的 32 位整数解码为 RGBA 颜色结构体；永不失败。
[[nodiscard]] constexpr base::config::Color AbgrToRgba(uint32_t abgr) noexcept
{
    return base::config::Color{
        static_cast<uint8_t>(abgr & 0xFFU),
        static_cast<uint8_t>((abgr >> 8U) & 0xFFU),
        static_cast<uint8_t>((abgr >> 16U) & 0xFFU),
        static_cast<uint8_t>((abgr >> 24U) & 0xFFU),
    };
}

/// 归一化亚克力材质色调：Windows DWM 亚克力在 alpha 为 0 时会退化为不透明渲染，
/// 因此将 alpha 钳制为最小 1，其余通道保持不变；永不失败。
[[nodiscard]] constexpr base::config::Color NormalizeAcrylicColor(base::config::Color color) noexcept
{
    if (color.a == 0U)
    {
        color.a = 1U;
    }
    return color;
}

} // namespace gp::engine::dwm
