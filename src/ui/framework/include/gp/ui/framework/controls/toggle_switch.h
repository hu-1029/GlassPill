#pragma once
#include <gp/ui/framework/animation.h>
#include <gp/ui/framework/controls/control.h>

#include <functional>
#include <string>

namespace gp::ui::framework
{
class ToggleSwitch : public Control
{
  public:
    explicit ToggleSwitch(std::wstring label = {}, bool checked = false);
    bool Checked() const noexcept
    {
        return m_checked;
    }
    void SetChecked(bool checked);
    std::function<void(bool)> onChanged;

  protected:
    Size OnMeasure(Size available) override;
    void Draw(Canvas& canvas, const Theme& theme) override;
    void Invoke(const Point*) override;
    bool OnAdvance(float seconds) override;
    virtual float MarkWidth() const noexcept
    {
        return metrics::kTrack;
    }
    virtual void DrawMark(Canvas& canvas, Rect rect, const Theme& theme);

  private:
    std::wstring m_label;
    bool m_checked;
    Animation m_thumb;
};
} // namespace gp::ui::framework
