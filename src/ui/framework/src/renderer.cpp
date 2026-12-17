#include "renderer.h"

#include "text_layout.h"

#include <wil/result.h>

#include <d3d11.h>

namespace gp::ui::framework
{
namespace
{
D2D1_COLOR_F ToColor(Color c) noexcept
{
    return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};
}

D2D1_RECT_F ToRect(Rect rect) noexcept
{
    return {rect.x, rect.y, rect.x + rect.width, rect.y + rect.height};
}
} // namespace

void Renderer::CreateDevice(HWND window, UINT width, UINT height)
{
    wil::com_ptr<ID3D11Device> device;
    const auto create = [&](D3D_DRIVER_TYPE driver) {
        return ::D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                   D3D11_SDK_VERSION, device.put(), nullptr, nullptr);
    };
    if (FAILED(create(D3D_DRIVER_TYPE_HARDWARE)))
        THROW_IF_FAILED(create(D3D_DRIVER_TYPE_WARP));

    auto dxgi = device.query<IDXGIDevice>();
    wil::com_ptr<ID2D1Device> drawing;
    THROW_IF_FAILED(::D2D1CreateDevice(dxgi.get(), nullptr, drawing.put()));
    THROW_IF_FAILED(drawing->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, m_context.put()));
    m_context->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    THROW_IF_FAILED(m_context->CreateSolidColorBrush(D2D1::ColorF(0U), m_brush.put()));

    wil::com_ptr<IDXGIAdapter> adapter;
    wil::com_ptr<IDXGIFactory2> factory;
    THROW_IF_FAILED(dxgi->GetAdapter(adapter.put()));
    THROW_IF_FAILED(adapter->GetParent(IID_PPV_ARGS(factory.put())));
    // 普通 HWND 交换链忽略透明度，改用预乘 Alpha 合成层保留系统背景。
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = width;
    desc.Height = height;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    THROW_IF_FAILED(factory->CreateSwapChainForComposition(device.get(), &desc, nullptr, m_chain.put()));
    THROW_IF_FAILED(::DCompositionCreateDevice(dxgi.get(), IID_PPV_ARGS(m_composition.put())));
    THROW_IF_FAILED(m_composition->CreateTargetForHwnd(window, FALSE, m_target.put()));
    wil::com_ptr<IDCompositionVisual> visual;
    THROW_IF_FAILED(m_composition->CreateVisual(visual.put()));
    THROW_IF_FAILED(visual->SetContent(m_chain.get()));
    THROW_IF_FAILED(m_target->SetRoot(visual.get()));
    THROW_IF_FAILED(m_composition->Commit());
    m_width = width;
    m_height = height;
}

void Renderer::SetSurface(UINT width, UINT height, Dpi dpi)
{
    const bool resize = width != m_width || height != m_height;
    if (!resize && dpi.value == m_dpi.value)
        return;
    // ResizeBuffers 前必须解除对旧后台缓冲区的所有引用。
    m_context->SetTarget(nullptr);
    if (resize)
        THROW_IF_FAILED(m_chain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0));
    wil::com_ptr<IDXGISurface> surface;
    THROW_IF_FAILED(m_chain->GetBuffer(0, IID_PPV_ARGS(surface.put())));
    const float resolution = static_cast<float>(dpi.value);
    const auto props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), resolution, resolution);
    wil::com_ptr<ID2D1Bitmap1> bitmap;
    THROW_IF_FAILED(m_context->CreateBitmapFromDxgiSurface(surface.get(), &props, bitmap.put()));
    m_context->SetDpi(resolution, resolution);
    m_context->SetTarget(bitmap.get());
    m_width = width;
    m_height = height;
    m_dpi = dpi;
}

HRESULT Renderer::Draw(HWND window, UINT width, UINT height, Dpi dpi, const Theme& theme, bool mica,
                       std::wstring_view title, Element* root) noexcept
try
{
    if (!m_chain)
        CreateDevice(window, width, height);
    SetSurface(width, height, dpi);
    m_context->BeginDraw();
    m_context->Clear(ToColor(mica ? Color{} : theme.background));
    const auto size = m_context->GetSize();
    // 右侧为三个系统按钮预留空间。
    Text(title, {metrics::kPadding, 0, size.width - metrics::kCaptionReserved, kTitleHeight}, metrics::kCaption,
         theme.text);
    if (root)
        root->Render(*this, theme);
    THROW_IF_FAILED(m_context->EndDraw());
    return m_chain->Present(1, 0);
}
CATCH_RETURN()

void Renderer::PushClip(Rect rect) noexcept
{
    m_context->PushAxisAlignedClip(ToRect(rect), D2D1_ANTIALIAS_MODE_ALIASED);
}

void Renderer::PopClip() noexcept
{
    m_context->PopAxisAlignedClip();
}

void Renderer::Fill(Rect rect, Color color) noexcept
{
    m_brush->SetColor(ToColor(color));
    m_context->FillRectangle(ToRect(rect), m_brush.get());
}

void Renderer::Text(std::wstring_view text, Rect rect, float fontSize, Color color)
{
    Label(text, rect, {fontSize}, color);
}

void Renderer::Label(std::wstring_view text, Rect rect, TextStyle style, Color color)
{
    if (text.empty() || rect.width <= 0 || rect.height <= 0)
        return;
    const auto layout = LayoutText(text, {rect.width, rect.height}, style);
    m_brush->SetColor(ToColor(color));
    m_context->DrawTextLayout({rect.x, rect.y}, layout.get(), m_brush.get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void Renderer::Rounded(Rect rect, float radius, Color fill, Color border, float stroke) noexcept
{
    if (rect.width <= stroke || rect.height <= stroke)
        return;
    const D2D1_ROUNDED_RECT shape{ToRect(rect), radius, radius};
    if (fill.a)
    {
        m_brush->SetColor(ToColor(fill));
        m_context->FillRoundedRectangle(shape, m_brush.get());
    }
    if (border.a && stroke > 0)
    {
        rect.x += stroke / 2;
        rect.y += stroke / 2;
        rect.width -= stroke;
        rect.height -= stroke;
        m_brush->SetColor(ToColor(border));
        m_context->DrawRoundedRectangle(D2D1::RoundedRect(ToRect(rect), radius, radius), m_brush.get(), stroke);
    }
}
} // namespace gp::ui::framework
