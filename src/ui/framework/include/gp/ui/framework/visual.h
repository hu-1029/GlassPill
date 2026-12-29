#pragma once

#include <gp/base/core/result.h>
#include <gp/base/math/visual.h>
#include <gp/ui/framework/element.h>

namespace gp::ui::framework
{
// 窗口保留浮点 DIP，直到渲染器按目标 DPI 栅格化。命中使用同一帧的裁剪几何。
struct WindowFrame
{
    Rect bounds;
    float radius{};
    Color tint;
    [[nodiscard]] bool Contains(Point point) const noexcept;
    void Draw(Canvas& canvas) const noexcept;
};

[[nodiscard]] gp::Result<WindowFrame> SampleWindow(const base::math::Transition& motion, uint64_t nowUs) noexcept;

// 由宿主持有。静态路径必须独立于丢失的设备，Rebuild 只负责分配，不覆盖已显示的纯色。
struct VisualSurface
{
    virtual ~VisualSurface() = default;
    [[nodiscard]] virtual HRESULT Present(const WindowFrame& frame) noexcept = 0;
    virtual void ReleaseDevice() noexcept = 0;
    [[nodiscard]] virtual HRESULT PresentSolid(const WindowFrame& frame) noexcept = 0;
    [[nodiscard]] virtual HRESULT Rebuild() noexcept = 0;
};

// 每个表面独立持有。在下一次明确的设备变更和重新探测前，持续故障不会触发逐帧重建。
class VisualPresenter
{
  public:
    [[nodiscard]] HRESULT Present(VisualSurface& surface, base::math::Transition& motion, uint64_t nowUs) noexcept;
    [[nodiscard]] bool StaticOnly() const noexcept
    {
        return m_staticOnly;
    }
    void DeviceReplaced() noexcept
    {
        m_staticOnly = false;
    }

  private:
    bool m_staticOnly = false;
};
} // namespace gp::ui::framework
