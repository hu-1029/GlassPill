#include <gp/base/core/scope.h>
#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/controls/color_picker.h>
#include <gp/ui/framework/controls/slider.h>

#include "control_drawing.h"
#include "control_text.h"

#include <wil/result.h>

#include <cmath>
#include <utility>

namespace gp::ui::framework
{
using namespace metrics;
using namespace drawing;
namespace
{
void Checker(Canvas& canvas, Rect rect, const Theme& theme)
{
    canvas.Fill(rect, theme.background);
    bool odd = false;
    for (float y = 0; y < rect.height; y += kSmall)
    {
        for (float x = odd ? kSmall : 0; x < rect.width; x += 2 * kSmall)
            canvas.Fill({rect.x + x, rect.y + y, std::min(kSmall, rect.width - x), std::min(kSmall, rect.height - y)},
                        theme.controlBorder);
        odd = !odd;
    }
}

void Swatch(Canvas& canvas, Rect rect, Color color, const Theme& theme)
{
    Checker(canvas, rect, theme);
    canvas.Fill(rect, color);
    canvas.Rounded(rect, kRadius, {}, theme.controlBorder, kStroke);
}

enum class Channel
{
    Hue,
    Saturation,
    Brightness,
    Alpha
};

class ColorBar final : public Slider
{
  public:
    ColorBar(Channel channel, const ControlText& name, const Hsv& model)
        : Slider(0, channel == Channel::Hue     ? 359
                    : channel == Channel::Alpha ? 255
                                                : 100),
          m_channel(channel), m_model(model)
    {
        name.Bind(*this);
    }

  private:
    static float LabelWidth() noexcept
    {
        return (kValueWidth + kPadding) * TextScaleScope::Factor();
    }
    Channel m_channel;
    const Hsv& m_model;
    Rect Track() const noexcept override
    {
        const auto rect = Bounds();
        return {rect.x + LabelWidth(), rect.y + (rect.height - kPadding) / 2,
                std::max(0.f, rect.width - LabelWidth() - kValueWidth), kPadding};
    }
    Color Sample(double fraction) const noexcept
    {
        auto hsv = m_model;
        hsv.alpha = 255;
        switch (m_channel)
        {
        case Channel::Hue:
            hsv = {fraction * 360, 1, 1, 255};
            break;
        case Channel::Saturation:
            hsv.saturation = fraction;
            break;
        case Channel::Brightness:
            hsv.value = fraction;
            break;
        case Channel::Alpha:
            hsv.alpha = static_cast<uint8_t>(255 * fraction);
            break;
        }
        return HsvToRgb(hsv);
    }
    void Draw(Canvas& canvas, const Theme& theme) override
    {
        auto track = Track();
        if (m_channel == Channel::Alpha)
            Checker(canvas, track, theme);
        for (float i = 0; i < track.width; i += kStroke)
            canvas.Fill({track.x + i, track.y, kStroke, track.height},
                        Sample(std::min(1.f, i / std::max(1.f, track.width - kStroke))));
        const Rect mark{track.x + Fraction() * track.width - kSmall, track.y - kSmall, kGap, track.height + 2 * kSmall};
        canvas.Rounded(mark, kRadius, theme.popup, theme.focus, kFocus);
        auto label = Bounds();
        label.width = LabelWidth();
        canvas.Label(AccessibleName(), label, {kCaption}, theme.text);
        label.x = track.x + track.width;
        label.width = kValueWidth;
        canvas.Label(std::to_wstring(static_cast<int>(Value())), label, {kCaption, true}, theme.text);
    }
};

class RecentButton final : public Button
{
  public:
    RecentButton() : Button(L"") {}
    Color color{};

  private:
    void Draw(Canvas& canvas, const Theme& theme) override
    {
        canvas.Rounded(Bounds(), kRadius, Surface(theme));
        Swatch(canvas, Inset(Bounds(), kSmall, kSmall), color, theme);
    }
};
} // namespace

HexInput::HexInput(ColorPicker& owner) : m_owner(owner)
{
    SetAccessibleName(L"HEX #AARRGGBB");
}

std::wstring HexInput::Text() const
{
    return m_edit.empty() ? FormatHex(m_owner.Value()) : m_edit;
}

HRESULT HexInput::SetText(std::wstring_view text)
{
    const auto result = ParseHex(text);
    if (!result)
        return result.Error();
    CancelInput();
    m_owner.SetValue(result.Value());
    return S_OK;
}

void HexInput::CancelInput() noexcept
{
    m_edit.clear();
    m_invalid = false;
    Control::CancelInput();
}

bool HexInput::OnChar(wchar_t ch)
{
    if (!Enabled() || !Visible())
        return false;
    if (ch == L'\b')
    {
        if (m_edit.empty())
            m_edit = Text();
        if (m_edit.size() > 1)
            m_edit.pop_back();
    }
    else if (ch == L'#')
        m_edit = L"#";
    else if ((ch >= L'0' && ch <= L'9') || (ch >= L'A' && ch <= L'F') || (ch >= L'a' && ch <= L'f'))
    {
        if (m_edit.empty())
            m_edit = L"#";
        m_edit.push_back(ch);
    }
    else
        return false;
    m_invalid = false;
    if (m_edit.size() == 9)
        SetText(m_edit);
    Invalidate();
    return true;
}

bool HexInput::OnKey(const KeyEvent& event)
{
    if (!Enabled() || !Visible())
        return false;
    if (event.down && (::GetKeyState(VK_CONTROL) & 0x8000) != 0)
    {
        if (event.key == 'A')
        {
            CancelInput();
            return true;
        }
        if (event.key == 'V' && ::OpenClipboard(Window()))
        {
            GP_SCOPE_EXIT
            {
                ::CloseClipboard();
            };
            const auto handle = ::GetClipboardData(CF_UNICODETEXT);
            if (handle && ::GlobalSize(handle) >= 10 * sizeof(wchar_t))
            {
                if (auto* data = static_cast<const wchar_t*>(::GlobalLock(handle)))
                {
                    GP_SCOPE_EXIT
                    {
                        ::GlobalUnlock(handle);
                    };
                    m_invalid = data[9] != 0 || FAILED(SetText({data, 9}));
                    Invalidate();
                }
            }
            return true;
        }
    }
    return Control::OnKey(event);
}

void HexInput::Invoke(const Point* point)
{
    if (!point && !m_edit.empty())
        m_invalid = FAILED(SetText(m_edit));
    Invalidate();
}

void HexInput::Draw(Canvas& canvas, const Theme& theme)
{
    canvas.Rounded(Bounds(), kRadius, Surface(theme), m_invalid ? theme.error.icon : theme.controlBorder, kStroke);
    canvas.Label(Text() + (m_edit.empty() ? L"" : L"|"), Bounds(), {kBody, true}, theme.text);
}

struct ColorPicker::Panel final : Element
{
    ColorPicker& m_owner;
    Hsv m_model{};
    bool m_syncing{};
    std::array<ColorBar*, 4> m_bars{};
    std::array<RecentButton*, kRecentCount> m_buttons{};
    HexInput* m_hex{};
    Button* m_done{};

    template <class T, class... Args> T* Add(Args&&... args)
    {
        auto child = std::make_unique<T>(std::forward<Args>(args)...);
        auto* view = child.get();
        THROW_IF_FAILED(AddChild(std::move(child)));
        return view;
    }

    explicit Panel(ColorPicker& owner) : m_owner(owner)
    {
        m_overlay = true;
        SetVisible(false);
        labels::kTitle.Bind(*this);
        m_bars = {Add<ColorBar>(Channel::Hue, labels::kHue, m_model),
                  Add<ColorBar>(Channel::Saturation, labels::kSaturation, m_model),
                  Add<ColorBar>(Channel::Brightness, labels::kBrightness, m_model),
                  Add<ColorBar>(Channel::Alpha, labels::kAlpha, m_model)};
        for (size_t i = 0; i < m_bars.size(); ++i)
            m_bars[i]->onChanged = [this, i](double value) {
                if (m_syncing)
                    return;
                // 只更新当前通道。经过纯黑或灰色时保留用户上次选定的色相。
                switch (i)
                {
                case 0:
                    m_model.hue = value;
                    break;
                case 1:
                    m_model.saturation = value / 100;
                    break;
                case 2:
                    m_model.value = value / 100;
                    break;
                case 3:
                    m_model.alpha = static_cast<uint8_t>(value);
                    break;
                }
                const auto color = HsvToRgb(m_model);
                if (color == m_owner.m_color)
                    return;
                m_owner.m_color = color;
                m_owner.Invalidate();
                if (m_owner.onChanged)
                    m_owner.onChanged(color);
            };
        m_hex = Add<HexInput>(owner);
        for (auto& button : m_buttons)
        {
            button = Add<RecentButton>();
            button->onClick = [this, button] { m_owner.SetValue(button->color); };
        }
        m_done = Add<Button>(L"", ButtonStyle::Accent);
        labels::kDone.Bind(*m_done);
        m_done->onClick = [this] {
            m_owner.Close();
            m_owner.Focus(true);
        };
        Sync();
    }
    void Sync()
    {
        m_syncing = true;
        GP_SCOPE_EXIT
        {
            m_syncing = false;
        };
        m_model = RgbToHsv(m_owner.Value());
        m_bars[0]->SetValue(m_model.hue);
        m_bars[1]->SetValue(m_model.saturation * 100);
        m_bars[2]->SetValue(m_model.value * 100);
        m_bars[3]->SetValue(m_model.alpha);
        m_hex->CancelInput();
    }
    void Dismiss() noexcept override
    {
        m_owner.Close();
    }
    void OnArrange(Rect bounds) override
    {
        const auto area = Inset(bounds, kPadding, kPadding);
        const float row = area.height / 7;
        Rect line{area.x, area.y, area.width, row};
        for (auto* bar : m_bars)
        {
            bar->Arrange(line);
            line.y += row;
        }
        const float action = std::min(kButtonMin * TextScaleScope::Factor(), line.width / 3);
        m_hex->Arrange({line.x, line.y, std::max(0.f, line.width - action - kGap), row});
        m_done->Arrange({line.x + line.width - action, line.y, action, row});
        line.y += 2 * row;
        line.width /= kRecentCount;
        for (auto* button : m_buttons)
        {
            button->Arrange(Inset(line, kStroke, kStroke));
            line.x += line.width;
        }
    }
    void OnRender(Canvas& canvas, const Theme& theme) override
    {
        canvas.Rounded(Bounds(), kCardRadius, theme.popup, theme.controlBorder, kStroke);
        auto area = Inset(Bounds(), kPadding, kPadding);
        area.height /= 7;
        area.y += 5 * area.height;
        const auto& label = m_owner.Recent().empty() ? labels::kNoRecent : labels::kRecent;
        std::wstring text;
        canvas.Label(label.Resolve(text), area, {kCaption}, theme.textSecondary);
    }
};

ColorPicker::ColorPicker(Color color) : m_color(color)
{
    labels::kName.Bind(*this);
    THROW_IF_FAILED(AddChild(std::make_unique<Panel>(*this)));
}

ColorPicker::Panel& ColorPicker::Popup() const
{
    return static_cast<Panel&>(*Children().front());
}

void ColorPicker::SetValue(Color color)
{
    if (m_color == color)
        return;
    m_color = color;
    Popup().Sync();
    Invalidate();
    if (onChanged)
        onChanged(color);
}

bool ColorPicker::IsOpen() const noexcept
{
    return Popup().Visible();
}

void ColorPicker::Open()
{
    if (IsOpen() || !Enabled() || !Visible())
        return;
    auto& panel = Popup();
    for (size_t i = 0; i < panel.m_buttons.size(); ++i)
    {
        auto& button = *panel.m_buttons[i];
        button.SetVisible(i < m_count);
        if (i < m_count)
        {
            button.color = m_recent[i];
            button.SetAccessibleName(FormatHex(button.color));
        }
    }
    panel.SetVisible(true);
    OnArrange(Bounds());
    panel.m_hex->Focus(true);
}

void ColorPicker::Close() noexcept
{
    if (!IsOpen())
        return;
    Popup().SetVisible(false);
    const auto end = m_recent.begin() + static_cast<ptrdiff_t>(m_count);
    auto found = std::find(m_recent.begin(), end, m_color);
    if (found == end)
    {
        if (m_count == m_recent.size())
            --found;
        else
            ++m_count;
    }
    std::rotate(m_recent.begin(), found, found + 1);
    m_recent.front() = m_color;
}

void ColorPicker::Invoke(const Point*)
{
    if (IsOpen())
        Close();
    else
        Open();
}

Size ColorPicker::OnMeasure(Size available)
{
    const float factor = TextScaleScope::Factor();
    return {std::min(kComboMin * factor, available.width), std::max(kButton, kCheck * factor + 2 * kSmall)};
}

void ColorPicker::OnArrange(Rect bounds)
{
    if (!IsOpen())
        return;
    auto* root = static_cast<Element*>(this);
    while (root->Parent())
        root = root->Parent();
    const auto view = root->Bounds();
    const float factor = TextScaleScope::Factor();
    const float width = std::min(kPickerWidth * factor, view.width);
    const float height = std::min(7 * std::max(kRow, kCheck * factor + 2 * kSmall) + 2 * kPadding, view.height);
    const float below = bounds.y + bounds.height + kSmall;
    const float y = below + height <= view.y + view.height ? below : bounds.y - kSmall - height;
    Popup().Arrange({std::clamp(bounds.x, view.x, view.x + (view.width - width)),
                     std::clamp(y, view.y, view.y + (view.height - height)), width, height});
}

void ColorPicker::Draw(Canvas& canvas, const Theme& theme)
{
    canvas.Rounded(Bounds(), kRadius, Surface(theme), theme.controlBorder, kStroke);
    auto area = Inset(Bounds(), kGap, kSmall);
    Swatch(canvas, {area.x, area.y, kSection, area.height}, m_color, theme);
    area.x += kButton;
    area.width -= kButton;
    canvas.Label(FormatHex(m_color), area, {kBody, true}, Enabled() ? theme.text : theme.disabledText);
}
} // namespace gp::ui::framework
