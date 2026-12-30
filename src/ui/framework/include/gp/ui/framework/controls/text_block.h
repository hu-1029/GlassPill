#pragma once
#include <gp/ui/framework/element.h>

#include <string>
namespace gp::ui::framework
{
enum class TextLevel
{
    Title,
    Subtitle,
    Body,
    Caption,
    Brand
};
class TextBlock final : public Element
{
  public:
    explicit TextBlock(std::wstring text, TextLevel level = TextLevel::Body, bool wrap = true, bool ellipsis = true);
    void SetText(std::wstring text);

  protected:
    Size OnMeasure(Size available) override;
    void OnRender(Canvas& canvas, const Theme& theme) override;

  private:
    std::wstring m_text;
    TextStyle m_style;
    bool m_secondary;
};
} // namespace gp::ui::framework
