#include <gp/base/core/win32.h>
#include <gp/base/os/registry.h>
#include <gp/ui/framework/theme.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.ViewManagement.h>

namespace gp::ui::framework
{
namespace
{
float TextScale() noexcept
{
    try
    {
        using namespace winrt::Windows::UI::ViewManagement;
        return static_cast<float>(UISettings{}.TextScaleFactor());
    }
    catch (...)
    {
        return 1;
    }
}

Color SystemColor(int index) noexcept
{
    const auto value = ::GetSysColor(index);
    return {GetRValue(value), GetGValue(value), GetBValue(value), 255};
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
            {palette(0xFFFDE7E9U, 0xFF48272DU), palette(0xFFC42B1CU, 0xFFFF99A4U)},
            palette(0xFFF3F3F3U, 0xFF202020U),
            palette(0xFF141414U, 0xFFFFFFFFU),
            accent,
            tint(10),
            tint(20),
            foreground};
}

Theme Theme::Appearance(bool dark, const ContrastColors* contrast) noexcept
{
    if (contrast)
    {
        const auto& c = *contrast;
        Theme t{};
        t.dark = dark;
        t.highContrast = true;
        t.background = t.sidebar = t.cardBackground = t.popup = t.controlFill = t.controlHover = t.controlPressed =
            t.disabledFill = c.window;
        t.cardBorder = t.controlBorder = t.text = t.textSecondary = t.link = t.focus = c.text;
        t.disabledText = c.disabled;
        t.accent = t.accentHover = t.accentPressed = t.primary = t.primaryHover = t.primaryPressed = t.selection =
            c.highlight;
        t.onAccent = t.onPrimary = t.selectedText = c.highlightedText;
        t.info = t.success = t.warning = t.error = {c.window, c.text};
        return t;
    }
    const auto rgb = [dark](uint32_t light, uint32_t night) {
        return base::config::ColorFromArgb(0xFF000000U | (dark ? night : light));
    };
    auto t = Derive(dark, rgb(0x405FEB, 0x869DFF));
    t.background = rgb(0xF6F8FC, 0x171921);
    t.sidebar = rgb(0xEFF3FB, 0x1C202A);
    t.popup = t.cardBackground = rgb(0xFFFFFF, 0x222631);
    t.cardBorder = rgb(0xE1E5EF, 0x393F50);
    t.controlBorder = rgb(0x798298, 0x858EA5);
    t.controlFill = rgb(0xFFFFFF, 0x2B303F);
    t.controlHover = rgb(0xE9EEFC, 0x30394F);
    t.controlPressed = rgb(0xDFE7FF, 0x364573);
    t.text = rgb(0x1A2030, 0xF1F4FC);
    t.textSecondary = rgb(0x696F81, 0xBBC0CE);
    t.selection = rgb(0xDFE7FF, 0x364573);
    t.selectedText = t.focus = t.link = rgb(0x354FCC, 0xA7BBFF);
    t.primary = rgb(0x405FED, 0x405FED);
    t.primaryHover = rgb(0x354FCC, 0x354FCC);
    t.primaryPressed = rgb(0x2D43AF, 0x2D43AF);
    t.onPrimary = rgb(0xFFFFFF, 0xFFFFFF);
    t.success.icon = rgb(0x147953, 0x2DBE86);
    return t;
}

Theme Theme::FromSystem() noexcept
{
    const auto key = base::os::RegKey::Open(
        HKEY_CURRENT_USER, LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)", KEY_QUERY_VALUE);
    const bool dark = key && key.Value().ReadDword(L"AppsUseLightTheme").ValueOr(1U) == 0;
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    const bool system =
        !::SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) || (hc.dwFlags & HCF_HIGHCONTRASTON) != 0;
    const ContrastColors colors{SystemColor(COLOR_WINDOW), SystemColor(COLOR_WINDOWTEXT), SystemColor(COLOR_HIGHLIGHT),
                                SystemColor(COLOR_HIGHLIGHTTEXT), SystemColor(COLOR_GRAYTEXT)};
    auto theme = Appearance(dark, system ? &colors : nullptr);
    theme.textScale = TextScale();
    BOOL animate = FALSE;
    theme.animations = ::SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0) && animate;
    return theme;
}
} // namespace gp::ui::framework
