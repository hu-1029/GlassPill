#pragma once
#include <gp/ui/framework/color_model.h>
#include <gp/ui/framework/controls/control.h>

#include <array>
#include <functional>

namespace gp::ui::framework
{
class ColorPicker;

class HexInput final : public Control
{
  public:
    explicit HexInput(ColorPicker& owner);
    std::wstring Text() const;
    HRESULT SetText(std::wstring_view text);
    bool OnChar(wchar_t ch) override;
    bool OnKey(const KeyEvent& event) override;
    void CancelInput() noexcept override;

  protected:
    void Draw(Canvas& canvas, const Theme& theme) override;
    void Invoke(const Point*) override;

  private:
    ColorPicker& m_owner;
    std::wstring m_edit;
    bool m_invalid{};
};

class ColorPicker final : public Control
{
  public:
    explicit ColorPicker(Color color = {0, 0, 0, 255});
    Color Value() const noexcept
    {
        return m_color;
    }
    void SetValue(Color color);
    bool IsOpen() const noexcept;
    void Open();
    void Close() noexcept;
    std::span<const Color> Recent() const noexcept
    {
        return {m_recent.data(), m_count};
    }
    std::function<void(Color)> onChanged;

  protected:
    Size OnMeasure(Size available) override;
    void OnArrange(Rect bounds) override;
    void Draw(Canvas& canvas, const Theme& theme) override;
    void Invoke(const Point*) override;

  private:
    struct Panel;
    Panel& Popup() const;
    Color m_color;
    std::array<Color, metrics::kRecentCount> m_recent{};
    size_t m_count{};
};
} // namespace gp::ui::framework
