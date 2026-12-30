#pragma once
#include <gp/ui/framework/controls/control.h>

#include <string>
#include <string_view>

namespace gp::ui::framework
{
// 操作区域宽度不足时移到文字下方。折叠卡片的子项始终位于标题下方。
class SettingsCard : public Control
{
  public:
    SettingsCard(std::wstring icon, std::wstring title, std::wstring description = {});
    void SetDescription(std::wstring description);
    [[nodiscard]] std::wstring_view Description() const noexcept
    {
        return m_description;
    }

  protected:
    bool CanAddChild() const noexcept override
    {
        return Children().empty();
    }
    Size OnMeasure(Size available) override;
    void OnArrange(Rect bounds) override;
    void Draw(Canvas& canvas, const Theme& theme) override;
    void Invoke(const Point*) override {}
    virtual bool Expandable() const noexcept
    {
        return false;
    }
    virtual bool Open() const noexcept
    {
        return false;
    }
    Rect ActionRect() const noexcept override;
    Rect FocusRect() const noexcept override
    {
        return ActionRect();
    }

  private:
    std::wstring m_icon, m_title, m_description;
    float m_headerHeight{metrics::kCard};
    float m_right{};
    float m_titleHeight{}, m_detailHeight{}, m_labelWidth{};
    bool m_stacked = false;
};
} // namespace gp::ui::framework
