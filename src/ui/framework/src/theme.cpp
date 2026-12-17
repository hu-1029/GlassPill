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
    return {dark,
            accent,
            tint(10),
            tint(20),
            ColorFromArgb(dark ? 0xFFFFFFFFU : 0xE4000000U),
            ColorFromArgb(dark ? 0xC5FFFFFFU : 0x9E000000U),
            ColorFromArgb(dark ? 0xFF202020U : 0xFFF3F3F3U),
            ColorFromArgb(dark ? 0x0DFFFFFFU : 0xB3FFFFFFU),
            ColorFromArgb(dark ? 0x19000000U : 0x0F000000U),
            ColorFromArgb(dark ? 0x0FFFFFFFU : 0xB3FFFFFFU)};
}

Theme Theme::FromSystem() noexcept
{
    const auto key = base::os::RegKey::Open(
        HKEY_CURRENT_USER, LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)", KEY_QUERY_VALUE);
    const bool dark = key && key.Value().ReadDword(L"AppsUseLightTheme").ValueOr(1U) == 0;
    return Derive(dark, Accent());
}
} // namespace gp::ui::framework
