#pragma once
#include <gp/ui/framework/element.h>

namespace gp::ui::framework
{
enum class PreviewEffect
{
    Transparent,
    Solid,
    Acrylic
};
class EffectPreview final : public Element
{
  public:
    EffectPreview();
    void SetEffect(PreviewEffect effect, Color tint) noexcept;

  protected:
    Size OnMeasure(Size available) override;
    void OnRender(Canvas& canvas, const Theme& theme) override;

  private:
    PreviewEffect m_effect{};
    Color m_tint{};
};
} // namespace gp::ui::framework
