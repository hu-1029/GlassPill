#pragma once

#include <gp/base/core/win32.h>
#include <gp/ui/framework/dpi.h>
#include <gp/ui/framework/element.h>
#include <gp/ui/framework/metrics.h>

#include <wil/com.h>

#include <d2d1_1.h>
#include <dcomp.h>
#include <dxgi1_2.h>

namespace gp::ui::framework
{
inline constexpr float kTitleHeight = metrics::kHeader;

class Renderer final : private Canvas
{
  public:
    HRESULT Draw(HWND window, UINT width, UINT height, Dpi dpi, const Theme& theme, bool mica, std::wstring_view title,
                 Element* root) noexcept;

  private:
    void CreateDevice(HWND window, UINT width, UINT height);
    void SetSurface(UINT width, UINT height, Dpi dpi);
    void PushClip(Rect rect) noexcept override;
    void PopClip() noexcept override;
    void Fill(Rect rect, Color color) noexcept override;
    void Text(std::wstring_view text, Rect rect, float fontSize, Color color) override;

    void Label(std::wstring_view text, Rect rect, TextStyle style, Color color) override;
    void Rounded(Rect rect, float radius, Color fill, Color border, float stroke) noexcept override;
    wil::com_ptr<IDCompositionDevice> m_composition;
    wil::com_ptr<IDCompositionTarget> m_target;
    wil::com_ptr<IDXGISwapChain1> m_chain;
    wil::com_ptr<ID2D1DeviceContext> m_context;
    wil::com_ptr<ID2D1SolidColorBrush> m_brush;
    UINT m_width{}, m_height{};
    Dpi m_dpi{0};
};
} // namespace gp::ui::framework
