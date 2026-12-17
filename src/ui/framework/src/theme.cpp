#include <gp/base/core/win32.h>
#include <gp/base/os/registry.h>
#include <gp/ui/framework/theme.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winrt/Windows.UI.h>

namespace gp::ui::framework
{
namespace
{
Color Accent() noexcept
{
    try
    {
        using namespace winrt::Windows::UI::ViewManagement;
        const auto color = UISettings{}.GetColorValue(UIColorType::Accent);
        return {color.R, color.G, color.B, color.A};
    }
    catch (...)
    {
        // 无交互会话或 WinRT 不可用时保留可读的默认强调色。
        return {0, 120, 212, 255};
    }
}
} // namespace

Theme Theme::Derive(bool dark, Color accent) noexcept
{
    using base::config::ColorFromArgb;
    const auto tint = [=](int percent) {
        const auto mix = [=](int channel) {
            return static_cast<uint8_t>((channel * (100 - percent) + (dark ? 255 : 0) * percent + 50) / 100);
        };
        return Color{mix(accent.r), mix(accent.g), mix(accent.b), accent.a};
    };
    const auto palette = [dark](uint32_t light, uint32_t night) { return ColorFromArgb(dark ? night : light); };
    const auto luminance = (299 * accent.r + 587 * accent.g + 114 * accent.b) / 1000;
    const auto foreground = ColorFromArgb(luminance >= 145 ? 0xFF000000U : 0xFFFFFFFFU);
    return {dark,
            accent,
            tint(10),
            tint(20),
            ColorFromArgb(dark ? 0xFFFFFFFFU : 0xE4000000U),
            ColorFromArgb(dark ? 0xC5FFFFFFU : 0x9E000000U),
            ColorFromArgb(dark ? 0xFF202020U : 0xFFF3F3F3U),
            ColorFromArgb(dark ? 0x0DFFFFFFU : 0xB3FFFFFFU),
            ColorFromArgb(dark ? 0x19000000U : 0x0F000000U),
            palette(0xB3FFFFFFU, 0x0FFFFFFFU),
            palette(0x80FFFFFFU, 0x18FFFFFFU),
            palette(0x10000000U, 0x0AFFFFFFU),
            palette(0x60000000U, 0x90FFFFFFU),
            palette(0x08000000U, 0x09FFFFFFU),
            palette(0x65000000U, 0x60FFFFFFU),
            foreground,
            tint(dark ? 45 : 32),
            palette(0xFF141414U, 0xFFFFFFFFU),
            palette(0x10000000U, 0x14FFFFFFU),
            palette(0xFFFAFAFAU, 0xFF2C2C2CU),
            {palette(0xFFEAF3FFU, 0xFF20364DU), palette(0xFF0067C0U, 0xFF60CDFFU)},
            {palette(0xFFDFF6DDU, 0xFF263D2AU), palette(0xFF0F7B0FU, 0xFF6CCB5FU)},
            {palette(0xFFFFF4CEU, 0xFF433B22U), palette(0xFF9D5D00U, 0xFFFCE100U)},
            {palette(0xFFFDE7E9U, 0xFF48272DU), palette(0xFFC42B1CU, 0xFFFF99A4U)}};
}

Theme Theme::FromSystem() noexcept
{
    const auto key = base::os::RegKey::Open(
        HKEY_CURRENT_USER, LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)", KEY_QUERY_VALUE);
    const bool dark = key && key.Value().ReadDword(L"AppsUseLightTheme").ValueOr(1U) == 0;
    return Derive(dark, Accent());
}
} // namespace gp::ui::framework
