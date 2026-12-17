#pragma once
#include <gp/ui/framework/controls/toggle_switch.h>

namespace gp::ui::framework
{
class CheckBox final : public ToggleSwitch
{
  public:
    using ToggleSwitch::ToggleSwitch;

  protected:
    float MarkWidth() const noexcept override
    {
        return metrics::kCheck;
    }
    void DrawMark(Canvas& canvas, Rect rect, const Theme& theme) override;
};
} // namespace gp::ui::framework
