#pragma once

// 设置存储值类型（ConfigValue）与 32 位 RGBA/ARGB 颜色结构体及互转工具。

#include <cstdint>
#include <string>
#include <variant>

namespace gp::base::config
{

/// 设置后端支持的底层存储值联合类型。
using ConfigValue = std::variant<bool, int32_t, uint32_t, std::wstring>;

/// 8 位每通道 RGBA 颜色值，可与 0xAARRGGBB 格式的 uint32_t 无损互转。
struct Color
{
    uint8_t r = 0U;
    uint8_t g = 0U;
    uint8_t b = 0U;
    uint8_t a = 0U;

    /// 判断两个颜色值是否逐通道完全相等；永不失败。
    [[nodiscard]] constexpr bool operator==(const Color&) const noexcept = default;
};

/// 将 Color 编码为 0xAARRGGBB 格式的 32 位无符号整数；永不失败。
[[nodiscard]] constexpr uint32_t ColorToArgb(Color color) noexcept
{
    return (static_cast<uint32_t>(color.a) << 24U) | (static_cast<uint32_t>(color.r) << 16U) |
           (static_cast<uint32_t>(color.g) << 8U) | static_cast<uint32_t>(color.b);
}

/// 从 0xAARRGGBB 格式的 32 位无符号整数解码为 Color；永不失败。
[[nodiscard]] constexpr Color ColorFromArgb(uint32_t argb) noexcept
{
    return Color{
        static_cast<uint8_t>((argb >> 16U) & 0xFFU),
        static_cast<uint8_t>((argb >> 8U) & 0xFFU),
        static_cast<uint8_t>(argb & 0xFFU),
        static_cast<uint8_t>((argb >> 24U) & 0xFFU),
    };
}

} // namespace gp::base::config
