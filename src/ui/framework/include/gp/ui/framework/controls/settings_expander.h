#pragma once
#include <gp/ui/framework/controls/settings_card.h>
namespace gp::ui::framework
{
class SettingsExpander final : public SettingsCard
{
  public:
    SettingsExpander(std::wstring icon, std::wstring title, std::wstring description = {});
    void SetExpanded(bool expanded) noexcept;
    bool Expanded() const noexcept
    {
        return m_expanded;
    }

  protected:
    void OnChildAdded(Element& child) noexcept override
    {
        child.SetVisible(m_expanded);
    }
    bool Expandable() const noexcept override
    {
        return true;
    }
    bool Open() const noexcept override
    {
        return m_expanded;
    }
    void Invoke(const Point*) override;

  private:
    bool m_expanded{};
};
} // namespace gp::ui::framework
