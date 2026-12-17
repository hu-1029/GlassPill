#pragma once
#include <gp/ui/framework/controls/control.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gp::ui::framework
{
class ComboBox final : public Control
{
  public:
    explicit ComboBox(std::vector<std::wstring> items, size_t selected = 0);
    ~ComboBox() override;
    [[nodiscard]] size_t Selected() const noexcept
    {
        return m_selected;
    }
    [[nodiscard]] size_t Highlighted() const noexcept
    {
        return m_highlighted;
    }
    [[nodiscard]] bool IsOpen() const noexcept
    {
        return m_open;
    }
    HRESULT Select(size_t index);
    HRESULT Open() noexcept;
    void Close() noexcept;
    bool OnKey(const KeyEvent& event) override;
    bool OnMouse(const MouseEvent& event) override;
    void CancelInput() noexcept override;
    std::function<void(size_t)> onChanged;

  protected:
    Size OnMeasure(Size available) override;
    void OnArrange(Rect bounds) override;
    void Draw(Canvas& canvas, const Theme& theme) override;
    void Invoke(const Point*) override;

  private:
    friend struct AutomationNode;
    RECT ItemScreenBounds(size_t index) const noexcept;
    struct Popup;
    std::unique_ptr<Popup> m_popup;
    std::vector<std::wstring> m_items;
    size_t m_selected{}, m_highlighted{};
    bool m_open{};
    Rect m_anchor{};
    void Highlight(size_t index) noexcept;
    void Step(bool next);
};
} // namespace gp::ui::framework
