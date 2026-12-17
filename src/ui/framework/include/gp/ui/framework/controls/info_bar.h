#pragma once
#include <gp/ui/framework/element.h>

#include <string>
namespace gp::ui::framework
{
enum class Severity
{
    Info,
    Success,
    Warning,
    Error
};
class InfoBar final : public Element
{
  public:
    InfoBar(Severity severity, std::wstring message);
    void SetMessage(Severity severity, std::wstring message);

  protected:
    Size OnMeasure(Size available) override;
    void OnRender(Canvas& canvas, const Theme& theme) override;

  private:
    Severity m_severity;
    std::wstring m_message;
};
} // namespace gp::ui::framework
