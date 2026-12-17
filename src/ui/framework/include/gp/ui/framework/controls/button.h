#pragma once
#include <gp/ui/framework/controls/control.h>

#include <functional>
#include <string>
namespace gp::ui::framework
{
enum class ButtonStyle
{
    Standard,
    Accent,
    Link
};
class Button : public Control
{
  public:
    explicit Button(std::wstring text, ButtonStyle style = ButtonStyle::Standard);
    std::function<void()> onClick;

  protected:
    Size OnMeasure(Size available) override;
    void Draw(Canvas& canvas, const Theme& theme) override;
    void Invoke(const Point*) override;

  private:
    std::wstring m_text;
    ButtonStyle m_style;
};

class HyperlinkButton final : public Button
{
  public:
    explicit HyperlinkButton(std::wstring text);
};
} // namespace gp::ui::framework
