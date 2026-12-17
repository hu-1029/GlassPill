#include <gp/ui/framework/color_model.h>

#include <algorithm>
#include <cmath>
#include <format>

namespace gp::ui::framework
{
Hsv RgbToHsv(Color color) noexcept
{
    const auto [low, high] = std::minmax({color.r, color.g, color.b});
    const double delta = high - low;
    if (!delta)
        return {0, 0, high / 255.0, color.a};
    const double sector = high == color.r   ? (color.g - color.b) / delta
                          : high == color.g ? 2 + (color.b - color.r) / delta
                                            : 4 + (color.r - color.g) / delta;
    return {sector < 0 ? 360 + sector * 60 : sector * 60, delta / high, high / 255.0, color.a};
}

Color HsvToRgb(Hsv hsv) noexcept
{
    const double hue = std::isfinite(hsv.hue) ? std::fmod(hsv.hue, 360.0) : 0;
    const double sector = (hue < 0 ? hue + 360 : hue) / 60;
    const auto unit = [](double x) { return std::isfinite(x) ? std::clamp(x, 0.0, 1.0) : 0.0; };
    const double value = unit(hsv.value);
    const double chroma = value * unit(hsv.saturation);
    const auto channel = [&](double offset) {
        const double k = std::fmod(sector + offset, 6.0);
        return static_cast<uint8_t>(std::lround(255 * (value - chroma * unit(std::min(k, 4 - k)))));
    };
    return {channel(5), channel(3), channel(1), hsv.alpha};
}

gp::Result<Color> ParseHex(std::wstring_view text) noexcept
{
    if (text.size() != 9 || text.front() != L'#')
        return gp::Fail(E_INVALIDARG);
    uint32_t argb = 0;
    for (wchar_t ch : text.substr(1))
    {
        unsigned digit{};
        if (ch >= L'0' && ch <= L'9')
            digit = ch - L'0';
        else if (ch >= L'A' && ch <= L'F')
            digit = ch - L'A' + 10;
        else if (ch >= L'a' && ch <= L'f')
            digit = ch - L'a' + 10;
        else
            return gp::Fail(E_INVALIDARG);
        argb = argb * 16 + digit;
    }
    return base::config::ColorFromArgb(argb);
}

std::wstring FormatHex(Color color)
{
    return std::format(L"#{:08X}", base::config::ColorToArgb(color));
}
} // namespace gp::ui::framework
