#pragma once
#include <gp/ui/framework/element.h>
#include <gp/ui/framework/metrics.h>

namespace gp::ui::framework
{
class Control : public Element
{
  public:
    Control() noexcept;
    bool OnMouse(const MouseEvent& event) override;
    bool OnKey(const KeyEvent& event) override;
    void CancelInput() noexcept override;
    [[nodiscard]] bool Hovered() const noexcept
    {
        return m_hovered;
    }
    [[nodiscard]] bool Pressed() const noexcept
    {
        return m_key != 0 || (m_down && m_hovered);
    }

  protected:
    virtual void Draw(Canvas& canvas, const Theme& theme) = 0;
    virtual void Invoke(const Point* point) = 0;
    virtual Rect FocusRect() const noexcept
    {
        return Bounds();
    }
    virtual Rect ActionRect() const noexcept
    {
        return Bounds();
    }
    Color Surface(const Theme& theme, bool accent = false) const noexcept;
    void OnHover(bool hovered) noexcept override;

  private:
    friend struct AutomationNode;
    void OnRender(Canvas& canvas, const Theme& theme) final;
    bool m_hovered{}, m_down{};
    unsigned m_key{};
};
} // namespace gp::ui::framework
