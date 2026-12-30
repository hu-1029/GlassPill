#include <gp/base/core/scope.h>
#include <gp/ui/framework/app_window.h>

#include "automation.h"
#include "renderer.h"

#include <wil/result.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <dwmapi.h>
#include <roapi.h>
#include <string>
#include <utility>
#include <windowsx.h>

namespace gp::ui::framework
{
namespace
{
constexpr UINT_PTR kAnimationTimer = 1;
using Clock = std::chrono::steady_clock;

int FrameHeight(UINT dpi) noexcept
{
    return ::GetSystemMetricsForDpi(SM_CYFRAME, dpi) + ::GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

LRESULT HitFrame(HWND window, LPARAM position, Dpi dpi) noexcept
{
    POINT point{GET_X_LPARAM(position), GET_Y_LPARAM(position)};
    RECT outer{}, buttons{};
    ::GetWindowRect(window, &outer);
    // DWM 未处理时仍以系统实际按钮区为准，保留最大化悬停的贴靠布局。
    if (SUCCEEDED(::DwmGetWindowAttribute(window, DWMWA_CAPTION_BUTTON_BOUNDS, &buttons, sizeof(buttons))))
    {
        POINT relative{point.x - outer.left, point.y - outer.top};
        if (::PtInRect(&buttons, relative))
        {
            const auto third = (buttons.right - buttons.left) / 3;
            if (relative.x < buttons.left + third)
                return HTMINBUTTON;
            return relative.x < buttons.right - third ? HTMAXBUTTON : HTCLOSE;
        }
    }
    if (!::IsZoomed(window) && point.y < outer.top + FrameHeight(dpi.value))
    {
        const auto corner = FrameHeight(dpi.value);
        if (point.x < outer.left + corner)
            return HTTOPLEFT;
        return point.x >= outer.right - corner ? HTTOPRIGHT : HTTOP;
    }
    const auto hit = ::DefWindowProcW(window, WM_NCHITTEST, 0, position);
    if (hit != HTCLIENT)
        return hit;
    ::ScreenToClient(window, &point);
    return point.y < dpi.ToPixels(kTitleHeight) ? HTCAPTION : HTCLIENT;
}
} // namespace

struct AppWindow::Impl
{
    HWND m_window{};
    bool m_apartment{};
    bool m_mica{};
    bool m_animating{};
    Clock::time_point m_lastFrame{};
    Dpi m_dpi{};
    WindowLength m_width, m_height;
    Theme m_theme{};
    std::wstring m_title;
    std::unique_ptr<Element> m_root;
    std::unique_ptr<Renderer> m_renderer;
    HRESULT m_error{S_OK};

    ~Impl()
    {
        if (m_window)
            ::DestroyWindow(m_window);
        m_renderer.reset();
        m_root.reset();
        if (m_apartment)
            ::RoUninitialize();
    }

    void RefreshTheme()
    {
        m_theme = Theme::FromSystem();
        const BOOL dark = m_theme.dark;
        ::DwmSetWindowAttribute(m_window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        const auto margins = m_theme.highContrast ? MARGINS{} : MARGINS{-1, -1, -1, -1};
        const auto backdrop = m_theme.highContrast ? DWMSBT_NONE : DWMSBT_MAINWINDOW;
        const auto frame = ::DwmExtendFrameIntoClientArea(m_window, &margins);
        const auto effect = ::DwmSetWindowAttribute(m_window, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
        m_mica = !m_theme.highContrast && SUCCEEDED(frame) && SUCCEEDED(effect);
        ::InvalidateRect(m_window, nullptr, FALSE);
    }

    void Paint()
    {
        PAINTSTRUCT paint{};
        ::BeginPaint(m_window, &paint);
        GP_SCOPE_EXIT
        {
            ::EndPaint(m_window, &paint);
        };
        RECT client{};
        THROW_IF_WIN32_BOOL_FALSE(::GetClientRect(m_window, &client));
        if (client.right <= 0 || client.bottom <= 0 || ::IsIconic(m_window))
            return;

        if (m_root)
        {
            const auto now = Clock::now();
            const float elapsed = m_animating ? std::chrono::duration<float>(now - m_lastFrame).count() : 0.0f;
            m_lastFrame = now;
            const Size size{m_dpi.ToDip(client.right), std::max(0.0f, m_dpi.ToDip(client.bottom) - kTitleHeight)};
            m_root->Measure(size);
            const bool active = m_root->Advance(m_theme.animations ? elapsed : 1.f) && m_theme.animations;
            m_root->Arrange({0, kTitleHeight, size.width, size.height});
            if (active && !m_animating)
                THROW_LAST_ERROR_IF(!::SetTimer(m_window, kAnimationTimer, 16, nullptr));
            if (!active && m_animating)
                ::KillTimer(m_window, kAnimationTimer);
            m_animating = active;
        }

        // ResizeBuffers、EndDraw、Present 都可能报告设备丢失。只重放一帧，持续故障交给调用方。
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            if (!m_renderer)
                m_renderer = std::make_unique<Renderer>();
            const auto hr =
                m_renderer->Draw(m_window, static_cast<UINT>(client.right), static_cast<UINT>(client.bottom), m_dpi,
                                 m_theme, m_mica, m_title, m_root.get());
            if (SUCCEEDED(hr))
                return;
            m_renderer.reset();
            if (attempt ||
                (hr != D2DERR_RECREATE_TARGET && hr != DXGI_ERROR_DEVICE_REMOVED && hr != DXGI_ERROR_DEVICE_RESET &&
                 hr != DXGI_ERROR_DEVICE_HUNG && hr != DXGI_ERROR_DRIVER_INTERNAL_ERROR))
                THROW_IF_FAILED(hr);
        }
    }

    bool Mouse(UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (!m_root)
            return false;
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        MouseEvent event{};
        if (message == WM_MOUSEWHEEL)
        {
            ::ScreenToClient(m_window, &point);
            event.action = MouseAction::Wheel;
            UINT lines = 3;
            ::SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
            const float step =
                lines == WHEEL_PAGESCROLL ? m_root->Bounds().height : static_cast<float>(lines) * metrics::kPadding;
            event.wheelDelta = -static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) * step / WHEEL_DELTA;
        }
        else if (message == WM_LBUTTONDOWN)
            event.action = MouseAction::Down;
        else if (message == WM_LBUTTONUP)
            event.action = MouseAction::Up;
        else
            event.action = MouseAction::Move;
        event.position = {m_dpi.ToDip(point.x), m_dpi.ToDip(point.y)};
        if (auto* overlay = m_root->Overlay())
        {
            if (message == WM_MOUSEWHEEL)
                return true;
            if (message == WM_LBUTTONDOWN && !overlay->Bounds().Contains(event.position))
            {
                overlay->Dismiss();
                return true;
            }
        }
        auto* hit = m_root->HitTest(event.position);
        if (hit && hit->IsOverlay() && ::GetCapture() != m_window)
            return true;
        if (message == WM_MOUSEMOVE)
        {
            TRACKMOUSEEVENT track{sizeof(TRACKMOUSEEVENT), TME_LEAVE, m_window, 0};
            ::TrackMouseEvent(&track);
        }
        if (message != WM_MOUSEWHEEL)
            m_root->UpdateHover(hit);
        if (hit && !hit->Enabled() && message != WM_MOUSEWHEEL)
            hit = nullptr;
        if (message == WM_LBUTTONDOWN)
        {
            ::SetFocus(m_window);
            if (hit != m_root->Focused())
                m_root->ClearFocus();
            for (auto* node = hit; node; node = node->Parent())
                if (node->Focus())
                {
                    ::SetCapture(m_window);
                    break;
                }
        }
        else if (message != WM_MOUSEWHEEL && ::GetCapture() == m_window)
        {
            hit = m_root->Focused();
        }
        GP_SCOPE_EXIT
        {
            if (message == WM_LBUTTONUP && ::GetCapture() == m_window)
                ::ReleaseCapture();
        };
        for (auto* node = hit; node; node = node->Parent())
            if (node->OnMouse(event))
                return true;
        return false;
    }

    LRESULT Dispatch(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        // 取色器轨道等命中几何和绘制必须处于同一文字缩放作用域。
        const metrics::TextScaleScope scale(m_theme.textScale);
        LRESULT result{};
        if (::DwmDefWindowProc(window, message, wParam, lParam, &result))
            return result;
        switch (message)
        {
        case WM_GETOBJECT:
            if (m_root && static_cast<LONG>(lParam) == UiaRootObjectId)
                return ReturnAutomationRoot(window, wParam, lParam, *m_root);
            break;
        case WM_NCCALCSIZE:
            if (wParam)
            {
                // 保留左右及底部原生缩放边框。最大化时避开屏幕外的上边框。
                auto& rect = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0];
                const auto top = rect.top;
                ::DefWindowProcW(window, message, wParam, lParam);
                rect.top = top + (::IsZoomed(window) ? FrameHeight(m_dpi.value) : 0);
                return 0;
            }
            break;
        case WM_NCHITTEST:
            return HitFrame(window, lParam, m_dpi);
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            Paint();
            return 0;
        case WM_TIMER:
            if (wParam != kAnimationTimer)
                break;
            [[fallthrough]];
        case WM_SIZE:
            if (message == WM_SIZE && wParam == SIZE_MINIMIZED && m_animating)
            {
                ::KillTimer(window, kAnimationTimer);
                m_animating = false;
            }
            ::InvalidateRect(window, nullptr, FALSE);
            return 0;
        case WM_GETDPISCALEDSIZE: {
            if (!lParam || !wParam || ::IsZoomed(window) || ::IsIconic(window))
                break;
            auto& size = *reinterpret_cast<SIZE*>(lParam);
            if (size.cx <= 0 || size.cy <= 0)
                break;
            const Dpi target{static_cast<UINT>(wParam)};
            size.cx = m_width.ScaleTo(size.cx, m_dpi, target);
            size.cy = m_height.ScaleTo(size.cy, m_dpi, target);
            return TRUE;
        }
        case WM_DPICHANGED: {
            if (m_root && m_root->Focused())
                m_root->Focused()->CancelInput();
            m_dpi.value = HIWORD(wParam);
            const auto& rect = *reinterpret_cast<RECT*>(lParam);
            THROW_IF_WIN32_BOOL_FALSE(::SetWindowPos(window, nullptr, rect.left, rect.top, rect.right - rect.left,
                                                     rect.bottom - rect.top, SWP_NOZORDER | SWP_NOACTIVATE));
            ::InvalidateRect(window, nullptr, FALSE);
            return 0;
        }
        case WM_SETTINGCHANGE:
        case WM_SYSCOLORCHANGE:
        case WM_DWMCOMPOSITIONCHANGED:
        case WM_THEMECHANGED:
            RefreshTheme();
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_MOUSEMOVE:
        case WM_MOUSEWHEEL:
            if (Mouse(message, wParam, lParam))
                return 0;
            break;
        case WM_MOUSELEAVE:
            if (m_root)
                m_root->UpdateHover(nullptr);
            return 0;
        case WM_ENTERSIZEMOVE:
            // 移动到另一块屏幕时撤销未完成的输入，保留键盘焦点。
            if (m_root && m_root->Focused())
                m_root->Focused()->CancelInput();
            break;
        case WM_CAPTURECHANGED:
            if (!lParam)
                break;
            [[fallthrough]];
        case WM_CANCELMODE:
        case WM_KILLFOCUS:
            if (m_root)
            {
                if (auto* overlay = m_root->Overlay())
                    overlay->Dismiss();
                m_root->ClearFocus();
            }
            break;
        case WM_CHAR:
            if (m_root && m_root->Focused() && m_root->Focused()->OnChar(static_cast<wchar_t>(wParam)))
                return 0;
            break;
        case WM_KEYDOWN:
        case WM_KEYUP:
            if (wParam == VK_ESCAPE && message == WM_KEYDOWN && m_root && m_root->Overlay())
            {
                auto* overlay = m_root->Overlay();
                auto* owner = overlay->Parent();
                overlay->Dismiss();
                if (owner)
                    owner->Focus(true);
                return 0;
            }
            if (wParam == VK_TAB && m_root)
            {
                if (message == WM_KEYDOWN)
                    m_root->MoveFocus((::GetKeyState(VK_SHIFT) & 0x8000) != 0);
                return 0;
            }
            if (m_root && m_root->Focused())
                m_root->Focused()->ShowKeyboardFocus();
            for (auto* node = m_root ? m_root->Focused() : nullptr; node; node = node->Parent())
                if (node->OnKey({static_cast<unsigned>(wParam), message == WM_KEYDOWN}))
                    return 0;
            break;
        case WM_DESTROY:
            m_root.reset();
            ::UiaReturnRawElementProvider(window, 0, 0, nullptr);
            ::PostQuitMessage(0);
            return 0;
        case WM_NCDESTROY:
            ::SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            m_window = nullptr;
            break;
        }
        return ::DefWindowProcW(window, message, wParam, lParam);
    }

    static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) noexcept
    {
        auto* self = reinterpret_cast<Impl*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE)
        {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams);
            self->m_window = window;
            ::SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self)
            return ::DefWindowProcW(window, message, wParam, lParam);
        try
        {
            return self->Dispatch(window, message, wParam, lParam);
        }
        catch (...)
        {
            self->m_error = wil::ResultFromCaughtException();
            ::PostMessageW(window, WM_CLOSE, 0, 0);
            return 0;
        }
    }
};

AppWindow::AppWindow() noexcept = default;
AppWindow::~AppWindow() = default;

HRESULT AppWindow::Create(std::wstring_view title, Size size) noexcept
try
{
    RETURN_HR_IF(E_UNEXPECTED, m_impl != nullptr);
    RETURN_HR_IF(E_INVALIDARG,
                 !(size.width > 0 && size.height > 0) || !std::isfinite(size.width) || !std::isfinite(size.height));
    const auto awareness = DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2;
    if (!::AreDpiAwarenessContextsEqual(::GetThreadDpiAwarenessContext(), awareness))
        RETURN_IF_WIN32_BOOL_FALSE(::SetProcessDpiAwarenessContext(awareness));
    auto state = std::make_unique<Impl>();
    RETURN_IF_FAILED(::RoInitialize(RO_INIT_SINGLETHREADED));
    state->m_apartment = true;
    state->m_title = title;
    state->m_dpi.value = ::GetDpiForSystem();
    WNDCLASSW wc{};
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpfnWndProc = Impl::Procedure;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"GlassPill.Settings.MainWindow";
    if (!::RegisterClassW(&wc) && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        RETURN_LAST_ERROR();
    const auto window =
        ::CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP, wc.lpszClassName, state->m_title.c_str(), WS_OVERLAPPEDWINDOW,
                          CW_USEDEFAULT, CW_USEDEFAULT, state->m_dpi.ToPixels(size.width),
                          state->m_dpi.ToPixels(size.height), nullptr, nullptr, wc.hInstance, state.get());
    RETURN_LAST_ERROR_IF(!window);
    state->m_dpi.value = ::GetDpiForWindow(window);
    state->RefreshTheme();
    RETURN_IF_WIN32_BOOL_FALSE(::SetWindowPos(window, nullptr, 0, 0, state->m_dpi.ToPixels(size.width),
                                              state->m_dpi.ToPixels(size.height),
                                              SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED));
    m_impl = std::move(state);
    return S_OK;
}
CATCH_RETURN()

HWND AppWindow::Handle() const noexcept
{
    return m_impl ? m_impl->m_window : nullptr;
}

HRESULT AppWindow::SetContent(std::unique_ptr<Element> root) noexcept
try
{
    RETURN_HR_IF(E_HANDLE, !Handle());
    RETURN_HR_IF(E_INVALIDARG, !root);
    // 窗口拥有独立的片段根，即使内容本身是按钮也有独立的控件节点。
    auto host = std::make_unique<Element>();
    host->SetAccessibleName(m_impl->m_title);
    host->m_window = Handle();
    RETURN_IF_FAILED(host->AddChild(std::move(root)));
    m_impl->m_root = std::move(host);
    m_impl->m_root->Invalidate();
    return S_OK;
}
CATCH_RETURN()

HRESULT AppWindow::Show(int command) noexcept
{
    RETURN_HR_IF(E_HANDLE, !Handle());
    ::ShowWindow(Handle(), command);
    return S_OK;
}

gp::Result<int> AppWindow::RunMessageLoop() noexcept
{
    if (!Handle())
        return gp::Fail(E_HANDLE);
    MSG msg{};
    for (;;)
    {
        const auto status = ::GetMessageW(&msg, nullptr, 0, 0);
        if (status == -1)
            return gp::Fail(HRESULT_FROM_WIN32(::GetLastError()));
        if (!status)
            break;
        ::TranslateMessage(&msg);
        ::DispatchMessageW(&msg);
    }
    if (FAILED(m_impl->m_error))
        return gp::Fail(m_impl->m_error);
    return static_cast<int>(msg.wParam);
}
} // namespace gp::ui::framework
