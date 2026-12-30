#pragma once
#include <gp/ui/framework/controls/radio_buttons.h>

namespace gp::ui::framework
{
class NavigationView final : public RadioButtons
{
  public:
    using RadioButtons::RadioButtons;

  protected:
    Size OnMeasure(Size available) override;
    void Draw(Canvas& canvas, const Theme& theme) override;
    bool OnAdvance(float seconds) override
    {
        return m_indicator.Advance(seconds);
    }
};
} // namespace gp::ui::framework
