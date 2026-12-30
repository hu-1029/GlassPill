#pragma once
#include <gp/ui/framework/controls/range_control.h>

namespace gp::ui::framework
{
class Slider : public RangeControl
{
  public:
    Slider(double minimum = 0, double maximum = 100, double step = 1, double value = 0);
    bool Dragging() const noexcept
    {
        return m_dragging;
    }
    bool OnMouse(const MouseEvent& event) override;
    void CancelInput() noexcept override;
    std::function<void(double)> onDragCompleted;

  protected:
    virtual Rect Track() const noexcept;
    Size OnMeasure(Size available) override;
    void Draw(Canvas& canvas, const Theme& theme) override;
    void Invoke(const Point*) override {}

  private:
    bool m_dragging{};
    float m_valueWidth{metrics::kValueWidth}, m_valueHeight{metrics::kCheck};
};
} // namespace gp::ui::framework
