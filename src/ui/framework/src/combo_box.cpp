#include <gp/base/core/scope.h>
#include <gp/ui/framework/controls/combo_box.h>
#include <gp/ui/framework/dpi.h>

#include "control_drawing.h"
#include "text_layout.h"

#include <wil/result.h>

#include <d2d1.h>
#include <utility>
#include <windowsx.h>

namespace gp::ui::framework
{
using namespace metrics;
using namespace drawing;

// 非激活工具窗口保留主窗口的键盘焦点。分层窗口使用重定向 DC，避免被父控件的裁剪区域截断。
struct ComboBox::Popup
{
    explicit Popup(ComboBox& owner) noexcept : m_owner(owner) {}
    ~Popup()
    {
        if (m_window)
            ::DestroyWindow(m_window);
    }
    ComboBox& m_owner;
    HWND m_window{};
    Dpi m_dpi{};
    size_t m_first{}, m_rows{};
    float m_rowHeight{kRow};
    Theme m_theme{};
    wil::com_ptr<ID2D1Factory> m_factory;
    wil::com_ptr<ID2D1DCRenderTarget> m_surface;

    void Show(HWND parent)
    {
        if (!m_window)
        {
            WNDCLASSW wc{};
            wc.lpfnWndProc = Procedure;
            wc.hInstance = ::GetModuleHandleW(nullptr);
            wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"GlassPill.ComboPopup";
            if (!::RegisterClassW(&wc) && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
                THROW_LAST_ERROR();
            m_window = ::CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"",
                                         WS_POPUP, 0, 0, 0, 0, parent, nullptr, wc.hInstance, this);
            THROW_LAST_ERROR_IF(!m_window);
            THROW_IF_WIN32_BOOL_FALSE(::SetLayeredWindowAttributes(m_window, 0, 255, LWA_ALPHA));
        }
        m_theme = Theme::FromSystem();
        m_rowHeight = std::max(kRow, m_owner.Bounds().height);
        m_dpi.value = ::GetDpiForWindow(parent);
        const auto anchor = m_owner.Bounds();
        POINT origin{m_dpi.ToPixels(anchor.x), m_dpi.ToPixels(anchor.y)};
        THROW_IF_WIN32_BOOL_FALSE(::ClientToScreen(parent, &origin));
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        THROW_IF_WIN32_BOOL_FALSE(::GetMonitorInfoW(::MonitorFromPoint(origin, MONITOR_DEFAULTTONEAREST), &monitor));
        const auto work = monitor.rcWork;
        const LONG below = origin.y + m_dpi.ToPixels(anchor.height + kSmall);
        const LONG above = origin.y - m_dpi.ToPixels(kSmall);
        const LONG space = std::max(work.bottom - below, above - work.top);
        const int fit = std::max(1, static_cast<int>((m_dpi.ToDip(space) - 2 * kSmall) / m_rowHeight));
        m_rows = std::min({m_owner.m_items.size(), static_cast<size_t>(kPopupRows), static_cast<size_t>(fit)});
        const LONG height = m_dpi.ToPixels(m_rowHeight * static_cast<float>(m_rows) + 2 * kSmall);
        const LONG width = std::min<LONG>(work.right - work.left, m_dpi.ToPixels(std::max(kComboMin, anchor.width)));
        const LONG y = below + height <= work.bottom ? below : std::max(work.top, above - height);
        const LONG x = std::clamp(origin.x, work.left, work.right - width);
        m_first = 0;
        Reveal();
        THROW_IF_WIN32_BOOL_FALSE(
            ::SetWindowPos(m_window, HWND_TOP, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW));
    }

    void Reveal() noexcept
    {
        const auto index = m_owner.Highlighted();
        if (index < m_first)
            m_first = index;
        else if (index >= m_first + m_rows)
            m_first = index + 1 - m_rows;
        if (m_window)
            ::InvalidateRect(m_window, nullptr, FALSE);
    }

    void Paint(HWND window)
    {
        PAINTSTRUCT ps{};
        const auto dc = ::BeginPaint(window, &ps);
        GP_SCOPE_EXIT
        {
            ::EndPaint(window, &ps);
        };
        RECT rect{};
        ::GetClientRect(window, &rect);
        if (!dc || rect.right <= 0 || rect.bottom <= 0)
            return;
        const float dpi = static_cast<float>(m_dpi.value);
        if (!m_factory)
            THROW_IF_FAILED(::D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_factory.put()));
        if (!m_surface)
        {
            const auto props = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
            THROW_IF_FAILED(m_factory->CreateDCRenderTarget(&props, m_surface.put()));
        }
        auto* target = m_surface.get();
        target->SetDpi(dpi, dpi);
        THROW_IF_FAILED(target->BindDC(dc, &rect));
        const auto color = [](Color c) { return D2D1::ColorF(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f); };
        wil::com_ptr<ID2D1SolidColorBrush> brush;
        THROW_IF_FAILED(target->CreateSolidColorBrush(color(m_theme.text), brush.put()));
        const auto width = m_dpi.ToDip(rect.right);
        const TextScaleScope scale(m_theme.textScale);
        target->BeginDraw();
        target->Clear(color(m_theme.popup));
        for (size_t i = 0; i < m_rows; ++i)
        {
            const auto index = m_first + i;
            const auto y = kSmall + m_rowHeight * static_cast<float>(i);
            if (index == m_owner.Highlighted())
            {
                brush->SetColor(color(m_theme.selection));
                target->FillRoundedRectangle(
                    D2D1::RoundedRect({kSmall, y, width - kSmall, y + m_rowHeight}, kRadius, kRadius), brush.get());
            }
            if (index == m_owner.Selected())
            {
                brush->SetColor(color(index == m_owner.Highlighted() ? m_theme.selectedText : m_theme.accent));
                target->FillRectangle({kSmall, y + kGap, kSmall + kIndicator, y + m_rowHeight - kGap}, brush.get());
            }
            brush->SetColor(color(index == m_owner.Highlighted() ? m_theme.selectedText : m_theme.text));
            const auto label = LayoutText(m_owner.m_items[index], {width - 2 * kPadding, m_rowHeight}, {kBody});
            target->DrawTextLayout({kPadding, y}, label.get(), brush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        THROW_IF_FAILED(target->EndDraw());
    }

    static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) noexcept
    try
    {
        if (message == WM_NCCREATE)
            ::SetWindowLongPtrW(window, GWLP_USERDATA,
                                reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        auto* self = reinterpret_cast<Popup*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
        if (self)
        {
            auto& owner = self->m_owner;
            switch (message)
            {
            case WM_MOUSEACTIVATE:
                return MA_NOACTIVATE;
            case WM_SETTINGCHANGE:
            case WM_SYSCOLORCHANGE:
            case WM_THEMECHANGED:
                owner.Close();
                break;
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT:
                self->Paint(window);
                return 0;
            case WM_MOUSEWHEEL:
                owner.Step(GET_WHEEL_DELTA_WPARAM(wParam) < 0);
                return 0;
            case WM_MOUSEMOVE:
            case WM_LBUTTONDOWN: {
                const float y = self->m_dpi.ToDip(GET_Y_LPARAM(lParam)) - kSmall;
                if (y >= 0 && y < static_cast<float>(self->m_rows) * self->m_rowHeight)
                {
                    const auto index = self->m_first + static_cast<size_t>(y / self->m_rowHeight);
                    if (message == WM_MOUSEMOVE)
                        owner.Highlight(index);
                    else
                        owner.Select(index);
                }
                return 0;
            }
            case WM_NCDESTROY:
                self->m_window = nullptr;
                ::SetWindowLongPtrW(window, GWLP_USERDATA, 0);
                break;
            }
        }
        return ::DefWindowProcW(window, message, wParam, lParam);
    }
    catch (...)
    {
        auto* self = reinterpret_cast<Popup*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
        if (self)
        {
            self->m_surface.reset();
            self->m_owner.Close();
        }
        return 0;
    }
};

ComboBox::ComboBox(std::vector<std::wstring> items, size_t selected)
    : m_items(std::move(items)), m_selected(selected < m_items.size() ? selected : 0), m_highlighted(m_selected)
{
    SetEnabled(!m_items.empty());
}

RECT ComboBox::ItemScreenBounds(size_t index) const noexcept
{
    RECT rect{};
    if (!m_open || !m_popup || index < m_popup->m_first || index >= m_popup->m_first + m_popup->m_rows ||
        !::GetWindowRect(m_popup->m_window, &rect))
        return {};
    const float top = kSmall + m_popup->m_rowHeight * static_cast<float>(index - m_popup->m_first);
    rect.bottom = rect.top + m_popup->m_dpi.ToPixels(top + m_popup->m_rowHeight);
    rect.top += m_popup->m_dpi.ToPixels(top);
    return rect;
}

ComboBox::~ComboBox() = default;

HRESULT ComboBox::Open() noexcept
try
{
    if (m_open || !Enabled() || !Visible() || m_items.empty())
        return S_FALSE;
    m_anchor = Bounds();
    m_highlighted = m_selected;
    if (Window())
    {
        if (!m_popup)
            m_popup = std::make_unique<Popup>(*this);
        m_popup->Show(Window());
    }
    m_open = true;
    Invalidate();
    return S_OK;
}
CATCH_RETURN()

void ComboBox::Close() noexcept
{
    if (m_open)
    {
        m_open = false;
        if (m_popup && m_popup->m_window)
            ::ShowWindow(m_popup->m_window, SW_HIDE);
        m_highlighted = m_selected;
        Invalidate();
    }
}

void ComboBox::CancelInput() noexcept
{
    Close();
    Control::CancelInput();
}

void ComboBox::Highlight(size_t index) noexcept
{
    if (index != m_highlighted)
    {
        m_highlighted = index;
        if (m_popup)
            m_popup->Reveal();
    }
}

HRESULT ComboBox::Select(size_t index)
{
    if (index >= m_items.size())
        return E_INVALIDARG;
    const bool changed = index != m_selected;
    m_selected = m_highlighted = index;
    Close();
    Invalidate();
    if (changed && onChanged)
        onChanged(index);
    return changed ? S_OK : S_FALSE;
}

void ComboBox::Step(bool next)
{
    if (m_items.empty())
        return;
    auto index = m_highlighted;
    if (next && index + 1 < m_items.size())
        ++index;
    else if (!next && index > 0)
        --index;
    if (m_open)
        Highlight(index);
    else
        Select(index);
}

void ComboBox::Invoke(const Point* point)
{
    if (!m_open)
        (void)Open();
    else if (point)
        Close();
    else
        Select(m_highlighted);
}

bool ComboBox::OnMouse(const MouseEvent& event)
{
    if (event.action == MouseAction::Wheel && m_open)
    {
        Step(event.wheelDelta > 0);
        return true;
    }
    return Control::OnMouse(event);
}

bool ComboBox::OnKey(const KeyEvent& event)
{
    if (!Enabled() || !Visible())
        return false;
    if (event.down && event.key == VK_ESCAPE && m_open)
    {
        CancelInput();
        return true;
    }
    if (event.down && (event.key == VK_DOWN || event.key == VK_UP))
    {
        Step(event.key == VK_DOWN);
        return true;
    }
    return Control::OnKey(event);
}

Size ComboBox::OnMeasure(Size available)
{
    Size desired{kComboMin, kButton};
    for (const auto& item : m_items)
    {
        const auto label = MeasureText(item, available, {kBody});
        desired.width = std::max(desired.width, label.width + 2 * kInset + kSection);
        desired.height = std::max(desired.height, label.height + 2 * kSmall);
    }
    desired.width = std::min(desired.width, available.width);
    return desired;
}

void ComboBox::OnArrange(Rect bounds)
{
    if (m_open && bounds != m_anchor)
        Close();
}

void ComboBox::Draw(Canvas& canvas, const Theme& theme)
{
    const auto text = Enabled() ? theme.text : theme.disabledText;
    canvas.Rounded(Bounds(), kRadius, Surface(theme), theme.cardBorder, kStroke);
    const auto rect = Inset(Bounds(), kInset, 0);
    if (!m_items.empty())
        canvas.Label(m_items[m_selected], {rect.x, rect.y, rect.width - kSection, rect.height}, {kBody}, text);
    Icon(canvas, m_open ? L"\uE70E" : L"\uE70D", {rect.x + rect.width - kIcon, rect.y, kIcon, rect.height}, text,
         kCaption);
}
} // namespace gp::ui::framework
