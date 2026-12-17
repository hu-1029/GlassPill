#pragma once
#include <gp/base/core/result.h>
#include <gp/ui/framework/theme.h>

#include <string>
#include <string_view>

namespace gp::ui::framework
{
// 色相以度为单位，饱和度和明度归一化；透明度保持原始字节精度。
struct Hsv
{
    double hue{}, saturation{}, value{};
    uint8_t alpha{255};
};
[[nodiscard]] Hsv RgbToHsv(Color color) noexcept;
[[nodiscard]] Color HsvToRgb(Hsv hsv) noexcept;
[[nodiscard]] gp::Result<Color> ParseHex(std::wstring_view text) noexcept;
[[nodiscard]] std::wstring FormatHex(Color color);
} // namespace gp::ui::framework
