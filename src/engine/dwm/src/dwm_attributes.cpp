#include <gp/engine/dwm/dwm_attributes.h>

namespace gp::engine::dwm
{

HRESULT SetSystemBackdrop(HWND hwnd, DWM_SYSTEMBACKDROP_TYPE backdropType) noexcept
{
    if (hwnd == nullptr)
    {
        return E_INVALIDARG;
    }

    static_assert(sizeof(DWM_SYSTEMBACKDROP_TYPE) == sizeof(DWORD),
                  "DWM_SYSTEMBACKDROP_TYPE 必须为 4 字节以匹配 DwmSetWindowAttribute 约定。");
    return ::DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdropType, sizeof(backdropType));
}

HRESULT SetBorderColor(HWND hwnd, COLORREF color) noexcept
{
    if (hwnd == nullptr)
    {
        return E_INVALIDARG;
    }

    return ::DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &color, sizeof(color));
}

HRESULT SetCornerPreference(HWND hwnd, DWM_WINDOW_CORNER_PREFERENCE preference) noexcept
{
    if (hwnd == nullptr)
    {
        return E_INVALIDARG;
    }

    static_assert(sizeof(DWM_WINDOW_CORNER_PREFERENCE) == sizeof(DWORD),
                  "DWM_WINDOW_CORNER_PREFERENCE 必须为 4 字节以匹配 DwmSetWindowAttribute 约定。");
    return ::DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &preference, sizeof(preference));
}

HRESULT SetDarkMode(HWND hwnd, bool enabled) noexcept
{
    if (hwnd == nullptr)
    {
        return E_INVALIDARG;
    }

    const BOOL value = enabled ? TRUE : FALSE;
    return ::DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &value, sizeof(value));
}

bool IsCloaked(HWND hwnd) noexcept
{
    if (hwnd == nullptr)
    {
        return false;
    }

    DWORD cloaked = 0U;
    const HRESULT hr = ::DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    return SUCCEEDED(hr) && cloaked != 0U;
}

} // namespace gp::engine::dwm
