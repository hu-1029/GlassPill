#include "message_window.h"

#include <gp/base/core/error.h>
#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>
#include <gp/contracts/ids/ids.h>

#include <dbt.h>
#include <utility>

namespace gp::apps::host
{

namespace
{

constexpr wchar_t kBroadcastWindowClass[] = L"GlassPill.Host.BroadcastWindow";

} // namespace

MessageWindow::~MessageWindow() noexcept
{
    Destroy();
}

HRESULT MessageWindow::Create(HINSTANCE instance, MessageWindowCallbacks callbacks) noexcept
{
    if (instance == nullptr)
    {
        return E_INVALIDARG;
    }
    if (m_messageHwnd != nullptr || m_broadcastHwnd != nullptr)
    {
        return S_FALSE;
    }

    m_instance = instance;
    m_callbacks = std::move(callbacks);
    m_taskbarCreatedMessage = ::RegisterWindowMessageW(gp::contracts::ids::kTaskbarCreatedMessage);
    m_hostCommandMessage = RegisterHostCommandMessage();

    WNDCLASSEXW messageClass = {};
    messageClass.cbSize = sizeof(messageClass);
    messageClass.lpfnWndProc = &MessageWindow::WindowProc;
    messageClass.hInstance = m_instance;
    messageClass.lpszClassName = gp::contracts::ids::kHostWindowClass;
    if (::RegisterClassExW(&messageClass) == 0U && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        const HRESULT hr = gp::base::core::HResultFromLastError();
        Destroy();
        return hr;
    }
    m_messageClassRegistered = true;

    WNDCLASSEXW broadcastClass = {};
    broadcastClass.cbSize = sizeof(broadcastClass);
    broadcastClass.lpfnWndProc = &MessageWindow::WindowProc;
    broadcastClass.hInstance = m_instance;
    broadcastClass.lpszClassName = kBroadcastWindowClass;
    if (::RegisterClassExW(&broadcastClass) == 0U && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
    {
        const HRESULT hr = gp::base::core::HResultFromLastError();
        Destroy();
        return hr;
    }
    m_broadcastClassRegistered = true;

    // 1. HWND_MESSAGE 仅消息窗口：承载单实例命令行转发消息
    m_messageHwnd = ::CreateWindowExW(0U, gp::contracts::ids::kHostWindowClass, L"GlassPill Host Message", 0U, 0, 0, 0,
                                      0, HWND_MESSAGE, nullptr, m_instance, this);
    if (m_messageHwnd == nullptr)
    {
        const HRESULT hr = gp::base::core::HResultFromLastError();
        Destroy();
        return hr;
    }

    // 2. 隐藏顶层窗口：TaskbarCreated 广播仅投递给顶层窗口，且托盘右键菜单需要可前置窗口
    m_broadcastHwnd = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kBroadcastWindowClass, L"GlassPill Host",
                                        WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, m_instance, this);
    if (m_broadcastHwnd == nullptr)
    {
        const HRESULT hr = gp::base::core::HResultFromLastError();
        Destroy();
        return hr;
    }

    return S_OK;
}

void MessageWindow::Destroy() noexcept
{
    if (m_broadcastHwnd != nullptr)
    {
        ::DestroyWindow(m_broadcastHwnd);
        m_broadcastHwnd = nullptr;
    }
    if (m_messageHwnd != nullptr)
    {
        ::DestroyWindow(m_messageHwnd);
        m_messageHwnd = nullptr;
    }
    if (m_broadcastClassRegistered && m_instance != nullptr)
    {
        ::UnregisterClassW(kBroadcastWindowClass, m_instance);
        m_broadcastClassRegistered = false;
    }
    if (m_messageClassRegistered && m_instance != nullptr)
    {
        ::UnregisterClassW(gp::contracts::ids::kHostWindowClass, m_instance);
        m_messageClassRegistered = false;
    }
    m_instance = nullptr;
    m_callbacks = {};
}

HWND MessageWindow::FindExisting() noexcept
{
    if (const HWND msgHwnd = ::FindWindowExW(HWND_MESSAGE, nullptr, gp::contracts::ids::kHostWindowClass, nullptr);
        msgHwnd != nullptr)
    {
        return msgHwnd;
    }
    return ::FindWindowW(gp::contracts::ids::kHostWindowClass, nullptr);
}

UINT MessageWindow::RegisterHostCommandMessage() noexcept
{
    return ::RegisterWindowMessageW(gp::contracts::ids::kHostCommandMessage);
}

LRESULT CALLBACK MessageWindow::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) noexcept
{
    if (message == WM_NCCREATE)
    {
        const auto* createStruct = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        if (createStruct != nullptr)
        {
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(createStruct->lpCreateParams));
        }
        return ::DefWindowProcW(hwnd, message, wParam, lParam);
    }

    auto* self = reinterpret_cast<MessageWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr)
    {
        return ::DefWindowProcW(hwnd, message, wParam, lParam);
    }

    if (message == WM_NCDESTROY)
    {
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return ::DefWindowProcW(hwnd, message, wParam, lParam);
    }

    return self->HandleMessage(hwnd, message, wParam, lParam);
}

LRESULT MessageWindow::HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) noexcept
{
    try
    {
        if (m_taskbarCreatedMessage != 0U && message == m_taskbarCreatedMessage)
        {
            GP_LOG_INFO("host", "received TaskbarCreated broadcast");
            if (m_callbacks.onTaskbarCreated)
            {
                m_callbacks.onTaskbarCreated();
            }
            return 0;
        }

        if (m_hostCommandMessage != 0U && message == m_hostCommandMessage)
        {
            const auto cmd = static_cast<HostMessageCommand>(wParam);
            GP_LOG_INFO("host", "received forwarded host command {}", static_cast<uint64_t>(wParam));
            if (m_callbacks.onHostCommand)
            {
                m_callbacks.onHostCommand(cmd);
            }
            return 0;
        }

        if (message == kDiagnosticsReady)
        {
            if (m_callbacks.onDiagnosticsReady)
                m_callbacks.onDiagnosticsReady();
            return 0;
        }

        if (message == kTrayCallbackMessage)
        {
            if (m_callbacks.onTrayCallback)
            {
                m_callbacks.onTrayCallback(wParam, lParam);
            }
            return 0;
        }

        if (hwnd == m_broadcastHwnd && m_callbacks.onDisplaysChanged &&
            (message == WM_DISPLAYCHANGE || message == WM_DPICHANGED || message == WM_SETTINGCHANGE ||
             (message == WM_DEVICECHANGE && wParam == DBT_DEVNODES_CHANGED) ||
             (message == WM_POWERBROADCAST && (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND))))
            m_callbacks.onDisplaysChanged();

        if (message == WM_SETTINGCHANGE)
        {
            bool isThemeChange = (lParam == 0);
            if (!isThemeChange)
            {
                const auto* area = reinterpret_cast<PCWSTR>(lParam);
                isThemeChange = gp::base::core::EqualsIgnoreCase(area, L"ImmersiveColorSet");
            }
            if (isThemeChange && m_callbacks.onThemeChanged)
            {
                m_callbacks.onThemeChanged();
            }
            return 0;
        }

        if (message == WM_ENDSESSION)
        {
            if (wParam != FALSE && m_callbacks.onSessionEnd)
            {
                m_callbacks.onSessionEnd();
            }
            return 0;
        }

        if (message == WM_CLOSE)
        {
            if (m_callbacks.onSessionEnd)
            {
                m_callbacks.onSessionEnd();
            }
            return 0;
        }
    }
    catch (...)
    {
        GP_LOG_ERROR("host", "unhandled exception inside MessageWindow::HandleMessage (msg=0x{:X})", message);
    }

    return ::DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace gp::apps::host
