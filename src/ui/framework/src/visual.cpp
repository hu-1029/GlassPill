#include <gp/ui/framework/visual.h>

#include <d2d1.h>
#include <dxgi.h>

namespace gp::ui::framework
{
namespace
{
bool Lost(HRESULT hr) noexcept
{
    return hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
           hr == DXGI_ERROR_DEVICE_HUNG || hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}
} // namespace

bool WindowFrame::Contains(Point point) const noexcept
{
    const base::math::Box box{bounds.x, bounds.y, bounds.x + bounds.width, bounds.y + bounds.height, radius};
    return box.Contains(point.x, point.y);
}

void WindowFrame::Draw(Canvas& canvas) const noexcept
{
    canvas.Rounded(bounds, radius, tint);
}

gp::Result<WindowFrame> SampleWindow(const base::math::Transition& motion, uint64_t nowUs) noexcept
{
    const auto frame = motion.Sample(nowUs);
    const auto& box = frame.bounds;
    // 截止到单精度仍能保留子像素的范围，超限时不向绘制接口传入无穷或失真的几何。
    constexpr double limit = 1048576;
    if (!box.Valid() || box.left < -limit || box.top < -limit || box.right > limit || box.bottom > limit)
        return gp::Fail(E_INVALIDARG);
    const Rect bounds{static_cast<float>(box.left), static_cast<float>(box.top),
                      static_cast<float>(box.right - box.left), static_cast<float>(box.bottom - box.top)};
    return gp::Ok(WindowFrame{bounds, static_cast<float>(box.Radius()), base::config::ColorFromArgb(frame.argb)});
}

HRESULT VisualPresenter::Present(VisualSurface& surface, base::math::Transition& motion, uint64_t nowUs) noexcept
{
    const auto sampled = SampleWindow(motion, nowUs);
    if (sampled.Failed())
        return sampled.Error();
    const auto& frame = sampled.Value();
    if (!m_staticOnly)
    {
        const auto hr = surface.Present(frame);
        if (!Lost(hr))
            return hr;
        surface.ReleaseDevice();
    }

    // 先冻结，避免重建成功后继续跳向失效设备上的旧终点。
    if (!motion.Stop(nowUs))
        return E_INVALIDARG;
    auto solid = frame;
    solid.tint.a = 255;
    const bool retry = !m_staticOnly;
    m_staticOnly = true;
    const auto fallback = surface.PresentSolid(solid);
    if (FAILED(fallback))
        return fallback;
    if (!retry)
        return S_FALSE;
    auto hr = surface.Rebuild();
    if (SUCCEEDED(hr))
        hr = surface.Present(frame);
    if (FAILED(hr))
    {
        surface.ReleaseDevice();
        // 重放也可能在提交部分内容后失败，确保最后显示的仍是静态帧。
        const auto restored = surface.PresentSolid(solid);
        if (FAILED(restored))
            return restored;
        return hr;
    }
    m_staticOnly = false;
    return hr;
}
} // namespace gp::ui::framework
