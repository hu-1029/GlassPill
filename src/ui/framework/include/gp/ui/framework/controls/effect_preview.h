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

enum class PreviewShape
{
    FullWidth,
    CapsuleDock,
    SegmentedCapsule
};

struct PreviewAppearance
{
    PreviewEffect effect{PreviewEffect::Transparent};
    Color tint{};
    PreviewShape shape{PreviewShape::FullWidth};
    float cornerRadius{24.0f};
    float floatMargin{4.0f};
    Color borderColor{};
    bool hideBorder{false};
};

class EffectPreview final : public Element
{
  public:
    EffectPreview();
    void SetEffect(PreviewEffect effect, Color tint) noexcept;
    void SetAppearance(const PreviewAppearance& appearance) noexcept;
    [[nodiscard]] const PreviewAppearance& Appearance() const noexcept
    {
        return m_appearance;
    }

  protected:
    Size OnMeasure(Size available) override;
    void OnRender(Canvas& canvas, const Theme& theme) override;

  private:
    PreviewAppearance m_appearance{};
};
} // namespace gp::ui::framework
