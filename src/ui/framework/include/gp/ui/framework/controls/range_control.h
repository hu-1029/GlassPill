#pragma once
#include <gp/ui/framework/controls/control.h>

#include <functional>
namespace gp::ui::framework
{
class RangeControl : public Control
{
  public:
    RangeControl(double minimum, double maximum, double step, double value);
    double Minimum() const noexcept
    {
        return m_minimum;
    }
    double Maximum() const noexcept
    {
        return m_maximum;
    }
    double Step() const noexcept
    {
        return m_step;
    }
    double Value() const noexcept
    {
        return m_value;
    }
    // 限制到闭区间，以最小值为步长起点。末段不足一步时仍允许到达最大值。
    HRESULT SetValue(double value);
    HRESULT SetRange(double minimum, double maximum, double step);
    bool OnKey(const KeyEvent& event) override;
    std::function<void(double)> onChanged;

  protected:
    void Nudge(bool increase);
    float Fraction() const noexcept;

  private:
    double m_minimum{}, m_maximum{}, m_step{1}, m_value{};
};
} // namespace gp::ui::framework
