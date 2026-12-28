#include "tray_icon.h"

#include <gp/base/i18n/i18n.h>
#include <gp/base/log/log.h>
#include <gp/base/os/registry.h>

#include "resource.h"

#include <cwchar>
#include <shellapi.h>
#include <utility>
#include <windowsx.h>

namespace gp::apps::host
{

namespace
{

// 固定托盘图标 GUID，用于让 Windows 持久记住用户对托盘显示位置的设置。
// {9B4E2B61-7A1E-4D9C-8B47-6D3B8E2C1A54}
constexpr GUID kTrayIconGuid = {
    0x9B4E2B61UL,
    0x7A1EU,
    0x4D9CU,
    {0x8BU, 0x47U, 0x6DU, 0x3BU, 0x8EU, 0x2CU, 0x1AU, 0x54U},
};

constexpr UINT kFallbackTrayIconId = 1U;

constexpr UINT kMenuOpenSettings = 1001U;
constexpr UINT kMenuTogglePause = 1002U;
constexpr UINT kMenuReload = 1003U;
constexpr UINT kMenuExportDiagnostics = 1004U;
constexpr UINT kMenuAbout = 1005U;
constexpr UINT kMenuQuit = 1006U;

bool IsSystemTaskbarLightTheme() noexcept
{
    const auto keyRes = gp::base::os::RegKey::Open(
        HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", KEY_READ);
    if (keyRes.Failed())
    {
        return false;
    }
    const auto valueRes = keyRes.Value().ReadDword(L"SystemUsesLightTheme");
    return valueRes.Ok() && valueRes.Value() != 0U;
}

template <size_t N> void CopyText(wchar_t (&dest)[N], std::wstring_view text) noexcept
{
    const size_t copyLen = (text.size() < N) ? text.size() : N - 1U;
    if (copyLen > 0U)
    {
        std::wmemcpy(dest, text.data(), copyLen);
    }
    dest[copyLen] = L'\0';
}

} // namespace

TrayIcon::~TrayIcon() noexcept
{
    Destroy();
}

HRESULT TrayIcon::Create(HINSTANCE instance, HWND ownerHwnd, UINT callbackMessage, TrayIconCallbacks callbacks) noexcept
{
    if (instance == nullptr || ownerHwnd == nullptr || callbackMessage == 0U)
    {
        return E_INVALIDARG;
    }

    m_instance = instance;
    m_hwnd = ownerHwnd;
    m_callbackMessage = callbackMessage;
    m_callbacks = std::move(callbacks);

    m_addPending = ::FindWindowW(L"Shell_TrayWnd", nullptr) != nullptr;
    return S_OK;
}

void TrayIcon::Destroy() noexcept
{
    m_addPending = false;
    if (m_added && m_hwnd != nullptr)
    {
        NOTIFYICONDATAW nid = {};
        nid.cbSize = sizeof(nid);
        nid.hWnd = m_hwnd;
        if (m_useGuid)
        {
            nid.uFlags = NIF_GUID;
            nid.guidItem = kTrayIconGuid;
        }
        else
        {
            nid.uID = kFallbackTrayIconId;
        }
        (void)::Shell_NotifyIconW(NIM_DELETE, &nid);
        m_added = false;
    }

    m_icon.reset();
    m_hwnd = nullptr;
    m_instance = nullptr;
    m_callbacks = {};
}

void TrayIcon::OnTaskbarCreated() noexcept
{
    m_added = false;
    m_addPending = true;
}

void TrayIcon::FlushPendingIcon() noexcept
{
    if (!m_addPending || !m_hwnd)
    {
        return;
    }
    m_addPending = false;
    LARGE_INTEGER begin{}, loaded{}, end{};
    ::QueryPerformanceCounter(&begin);
    (void)ReloadThemeIconHandle();
    ::QueryPerformanceCounter(&loaded);
    const bool added = AddIcon();
    ::QueryPerformanceCounter(&end);
    GP_LOG_INFO("boot", "host={} event=TrayIconAdd qpc={} loaded={} end={} added={}", ::GetCurrentProcessId(),
                begin.QuadPart, loaded.QuadPart, end.QuadPart, added);
    if (!added)
    {
        GP_LOG_WARN("host", "Shell_NotifyIconW(NIM_ADD) failed; will retry on TaskbarCreated");
    }
}

void TrayIcon::RefreshThemeIcon() noexcept
{
    if (!ReloadThemeIconHandle() || !m_added || m_hwnd == nullptr)
    {
        return;
    }

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uFlags = NIF_ICON | (m_useGuid ? NIF_GUID : 0U);
    if (m_useGuid)
    {
        nid.guidItem = kTrayIconGuid;
    }
    else
    {
        nid.uID = kFallbackTrayIconId;
    }
    nid.hIcon = m_icon.get();
    if (::Shell_NotifyIconW(NIM_MODIFY, &nid) == FALSE)
    {
        GP_LOG_WARN("host", "failed to update tray icon on theme change");
    }
}

void TrayIcon::SetTooltipKey(std::string_view key, bool safeMode) noexcept
{
    try
    {
        m_tooltipKey.assign(key);
    }
    catch (...)
    {
        return;
    }

    if (m_safeMode != safeMode)
    {
        m_safeMode = safeMode;
        if (m_added)
            RefreshThemeIcon();
    }
    RefreshTooltip();
}

void TrayIcon::SetEffectsPaused(bool paused) noexcept
{
    if (m_effectsPaused == paused)
        return;
    m_effectsPaused = paused;
    if (m_added && !m_safeMode)
        RefreshThemeIcon();
}

void TrayIcon::RefreshTooltip() noexcept
{
    if (!m_added || m_hwnd == nullptr)
    {
        return;
    }

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uFlags = NIF_TIP | NIF_SHOWTIP | (m_useGuid ? NIF_GUID : 0U);
    if (m_useGuid)
    {
        nid.guidItem = kTrayIconGuid;
    }
    else
    {
        nid.uID = kFallbackTrayIconId;
    }
    CopyText(nid.szTip, base::i18n::GetString(m_tooltipKey));
    (void)::Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayIcon::ShowWarning(std::wstring_view title, std::wstring_view message) noexcept
{
    // 安全模式与冲突提示不能因延后添加而丢失。
    FlushPendingIcon();
    if (!m_added || !m_hwnd)
    {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = m_hwnd;
    nid.uFlags = NIF_INFO | (m_useGuid ? NIF_GUID : 0U);
    nid.uID = m_useGuid ? 0U : kFallbackTrayIconId;
    nid.guidItem = kTrayIconGuid;
    nid.dwInfoFlags = NIIF_WARNING;
    CopyText(nid.szInfoTitle, title);
    CopyText(nid.szInfo, message);
    if (!::Shell_NotifyIconW(NIM_MODIFY, &nid))
    {
        GP_LOG_WARN("host", "failed to display tray warning");
    }
}

void TrayIcon::HandleCallback(WPARAM wParam, LPARAM lParam) noexcept
{
    try
    {
        const UINT event = LOWORD(lParam);
        if (event == WM_CONTEXTMENU)
        {
            POINT anchor = {GET_X_LPARAM(wParam), GET_Y_LPARAM(wParam)};
            if (wParam == 0U)
            {
                (void)::GetCursorPos(&anchor);
            }
            if (m_callbacks.onBeforeMenu)
                m_callbacks.onBeforeMenu();
            ShowContextMenu(anchor);
            return;
        }

        if (event == NIN_SELECT || event == NIN_KEYSELECT || event == WM_LBUTTONDBLCLK)
        {
            if (m_callbacks.onOpenSettings)
            {
                m_callbacks.onOpenSettings();
            }
        }
    }
    catch (...)
    {
        GP_LOG_ERROR("host", "unhandled exception in TrayIcon::HandleCallback");
    }
}

bool TrayIcon::AddIcon() noexcept
{
    if (m_hwnd == nullptr)
    {
        return false;
    }

    auto tryAdd = [&](bool withGuid) noexcept -> bool {
        NOTIFYICONDATAW nid = {};
        nid.cbSize = sizeof(nid);
        nid.hWnd = m_hwnd;
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP | (withGuid ? NIF_GUID : 0U);
        nid.uCallbackMessage = m_callbackMessage;
        nid.hIcon = m_icon.get();
        CopyText(nid.szTip, base::i18n::GetString(m_tooltipKey));
        if (withGuid)
        {
            nid.guidItem = kTrayIconGuid;
        }
        else
        {
            nid.uID = kFallbackTrayIconId;
        }

        if (::Shell_NotifyIconW(NIM_ADD, &nid) == FALSE)
        {
            return false;
        }

        nid.uVersion = NOTIFYICON_VERSION_4;
        (void)::Shell_NotifyIconW(NIM_SETVERSION, &nid);
        m_useGuid = withGuid;
        m_added = true;
        return true;
    };

    if (tryAdd(true))
    {
        return true;
    }
    // 极少数开发目录移动场景下固定 GUID 可能绑定旧路径，回退到传统 uID 避免托盘不可见。
    return tryAdd(false);
}

bool TrayIcon::ReloadThemeIconHandle() noexcept
{
    if (m_instance == nullptr)
    {
        return false;
    }

    // 浅色任务栏选用深色图标、深色任务栏选用浅色图标，确保清晰可见。
    const bool darkInk = IsSystemTaskbarLightTheme();
    UINT iconResource = darkInk ? IDI_TRAY_DARK : IDI_TRAY_LIGHT;
    if (m_safeMode)
        iconResource = darkInk ? IDI_TRAY_DARK_SAFE : IDI_TRAY_LIGHT_SAFE;
    else if (m_effectsPaused)
        iconResource = darkInk ? IDI_TRAY_DARK_PAUSED : IDI_TRAY_LIGHT_PAUSED;
    const int iconWidth = ::GetSystemMetrics(SM_CXSMICON);
    const int iconHeight = ::GetSystemMetrics(SM_CYSMICON);
    HICON loaded = static_cast<HICON>(
        ::LoadImageW(m_instance, MAKEINTRESOURCEW(iconResource), IMAGE_ICON, iconWidth, iconHeight, LR_DEFAULTCOLOR));
    if (loaded == nullptr)
    {
        return false;
    }
    m_icon.reset(loaded);
    return true;
}

void TrayIcon::ShowContextMenu(POINT anchor) noexcept
{
    if (m_hwnd == nullptr)
    {
        return;
    }

    wil::unique_hmenu menu(::CreatePopupMenu());
    if (!menu)
    {
        return;
    }

    const bool available = m_callbacks.hasUpdate && m_callbacks.hasUpdate();
    (void)::AppendMenuW(
        menu.get(), MF_STRING, kMenuOpenSettings,
        base::i18n::GetString(available ? "host.tray.update_available" : "host.tray.open_settings").c_str());
    (void)::AppendMenuW(menu.get(), MF_SEPARATOR, 0U, nullptr);
    (void)::AppendMenuW(menu.get(), MF_STRING | (IsEffectsPaused() ? MF_CHECKED : MF_UNCHECKED), kMenuTogglePause,
                        base::i18n::GetString("host.tray.pause_effects").c_str());
    (void)::AppendMenuW(menu.get(), MF_STRING, kMenuReload, base::i18n::GetString("host.tray.reload").c_str());
    (void)::AppendMenuW(menu.get(), MF_STRING, kMenuExportDiagnostics,
                        base::i18n::GetString("host.tray.export_diagnostics").c_str());
    (void)::AppendMenuW(menu.get(), MF_SEPARATOR, 0U, nullptr);
    (void)::AppendMenuW(menu.get(), MF_STRING, kMenuAbout, base::i18n::GetString("host.tray.about").c_str());
    (void)::AppendMenuW(menu.get(), MF_STRING, kMenuQuit, base::i18n::GetString("host.tray.quit").c_str());
    (void)::SetMenuDefaultItem(menu.get(), kMenuOpenSettings, FALSE);

    (void)::SetForegroundWindow(m_hwnd);
    constexpr UINT kMenuFlags = TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY;
    const BOOL rawChoice = ::TrackPopupMenuEx(menu.get(), kMenuFlags, anchor.x, anchor.y, m_hwnd, nullptr);
    const UINT chosen = static_cast<UINT>(rawChoice);
    (void)::PostMessageW(m_hwnd, WM_NULL, 0U, 0L);

    switch (chosen)
    {
    case kMenuOpenSettings:
        if (m_callbacks.onOpenSettings)
        {
            m_callbacks.onOpenSettings();
        }
        break;
    case kMenuTogglePause:
        SetEffectsPaused(!IsEffectsPaused());
        if (m_callbacks.onTogglePause)
        {
            m_callbacks.onTogglePause(IsEffectsPaused());
        }
        break;
    case kMenuReload:
        if (m_callbacks.onReload)
        {
            m_callbacks.onReload();
        }
        break;
    case kMenuExportDiagnostics:
        if (m_callbacks.onExportDiagnostics)
        {
            m_callbacks.onExportDiagnostics();
        }
        break;
    case kMenuAbout:
        if (m_callbacks.onAbout)
        {
            m_callbacks.onAbout();
        }
        break;
    case kMenuQuit:
        if (m_callbacks.onQuit)
        {
            m_callbacks.onQuit();
        }
        break;
    default:
        break;
    }
}

} // namespace gp::apps::host
