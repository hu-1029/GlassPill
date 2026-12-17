#pragma once
#include <gp/ui/framework/controls/range_control.h>

#include <string>
namespace gp::ui::framework
{
class NumberBox final : public RangeControl
{
  public:
    NumberBox(double minimum = 0, double maximum = 100, double step = 1, double value = 0);
    HRESULT Commit(std::wstring_view text);
    bool OnKey(const KeyEvent& event) override;
    bool OnChar(wchar_t ch) override;
    void CancelInput() noexcept override;

  protected:
    Size OnMeasure(Size available) override;
    void Draw(Canvas& canvas, const Theme& theme) override;
    void Invoke(const Point* point) override;

  private:
    std::wstring m_edit;
    bool m_invalid{};
};
} // namespace gp::ui::framework
