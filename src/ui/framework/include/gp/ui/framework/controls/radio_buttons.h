#pragma once
#include <gp/ui/framework/animation.h>
#include <gp/ui/framework/controls/control.h>

#include <functional>
#include <string>
#include <vector>

namespace gp::ui::framework
{
struct Choice
{
    std::wstring text;
    std::wstring icon;
};

// 整组占一个 Tab 停靠点，方向键在组内切换。
class RadioButtons : public Control
{
  public:
    explicit RadioButtons(std::vector<Choice> items, size_t selected = 0);
    [[nodiscard]] size_t Selected() const noexcept
    {
        return m_selected;
    }
    HRESULT Select(size_t index);
    [[nodiscard]] size_t RowAt(Point point) const noexcept;
    std::function<void(size_t)> onChanged;
    bool OnKey(const KeyEvent& event) override;
    bool OnMouse(const MouseEvent& event) override;

  protected:
    Size OnMeasure(Size available) override;
    void Draw(Canvas& canvas, const Theme& theme) override;
    void Invoke(const Point* point) override;
    Rect FocusRect() const noexcept override;
    Rect Row(size_t index) const noexcept;
    float m_rowHeight{metrics::kRow};
    std::vector<Choice> m_items;
    size_t m_hot{};
    Animation m_indicator;

  private:
    friend struct AutomationNode;
    size_t m_selected;
};
} // namespace gp::ui::framework
