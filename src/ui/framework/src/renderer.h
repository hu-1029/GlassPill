#pragma once

#include <gp/base/core/win32.h>
#include <gp/ui/framework/dpi.h>
#include <gp/ui/framework/element.h>

#include <wil/com.h>

#include <d2d1_1.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <map>

namespace gp::ui::framework
{
inline constexpr float kTitleHeight = 40.0f;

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

    wil::com_ptr<IDCompositionDevice> m_composition;
    wil::com_ptr<IDCompositionTarget> m_target;
    wil::com_ptr<IDXGISwapChain1> m_chain;
    wil::com_ptr<ID2D1DeviceContext> m_context;
    wil::com_ptr<ID2D1SolidColorBrush> m_brush;
    wil::com_ptr<IDWriteFactory> m_write;
    std::map<float, wil::com_ptr<IDWriteTextFormat>> m_formats;
    UINT m_width{}, m_height{};
    Dpi m_dpi{0};
};
} // namespace gp::ui::framework
