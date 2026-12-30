#include <gp/ui/framework/controls/number_box.h>
#include <gp/ui/framework/controls/slider.h>

#include "control_drawing.h"
#include "control_text.h"

#include <wil/result.h>

#include <charconv>
#include <cmath>
#include <format>

namespace gp::ui::framework
{
using namespace metrics;
using namespace drawing;

RangeControl::RangeControl(double minimum, double maximum, double step, double value)
{
    THROW_IF_FAILED(SetRange(minimum, maximum, step));
    THROW_IF_FAILED(SetValue(value));
}

HRESULT RangeControl::SetRange(double minimum, double maximum, double step)
{
    const double span = maximum - minimum;
    if (!std::isfinite(span) || span < 0 || !(step > 0) || !std::isfinite(step) || !std::isfinite(span / step))
        return E_INVALIDARG;
    m_minimum = minimum;
    m_maximum = maximum;
    m_step = step;
    Invalidate();
    RETURN_IF_FAILED(SetValue(m_value));
    return S_OK;
}

HRESULT RangeControl::SetValue(double value)
{
    if (!std::isfinite(value))
        return E_INVALIDARG;
    value = std::clamp(value, m_minimum, m_maximum);
    if (value != m_maximum)
    {
        const double ticks = std::round((value - m_minimum) / m_step);
        const double snapped = std::clamp(std::fma(ticks, m_step, m_minimum), m_minimum, m_maximum);
        value = m_maximum - value <= std::abs(snapped - value) ? m_maximum : snapped;
    }
    if (m_value == value)
        return S_FALSE;
    m_value = value;
    Invalidate();
    if (onChanged)
        onChanged(value);
    return S_OK;
}

float RangeControl::Fraction() const noexcept
{
    return m_minimum == m_maximum ? 0 : static_cast<float>((m_value - m_minimum) / (m_maximum - m_minimum));
}

void RangeControl::Nudge(bool increase)
{
    if (increase)
        SetValue(std::min(m_value + m_step, m_maximum));
    else if (m_value == m_maximum)
        SetValue(std::fma(std::ceil((m_maximum - m_minimum) / m_step) - 1, m_step, m_minimum));
    else
        SetValue(std::max(m_minimum, m_value - m_step));
}

bool RangeControl::OnKey(const KeyEvent& event)
{
    if (!Visible() || !Enabled() || !event.down)
        return false;
    switch (event.key)
    {
    case VK_HOME:
        SetValue(Minimum());
        break;
    case VK_END:
        SetValue(Maximum());
        break;
    case VK_LEFT:
    case VK_DOWN:
        Nudge(false);
        break;
    case VK_RIGHT:
    case VK_UP:
        Nudge(true);
        break;
    default:
        return false;
    }
    return true;
}

Slider::Slider(double minimum, double maximum, double step, double value) : RangeControl(minimum, maximum, step, value)
{
    labels::kSlider.Bind(*this);
}

Rect Slider::Track() const noexcept
{
    auto rect = Inset(Bounds(), kInset, 0);
    rect.y += rect.height - std::max(kCheck, m_valueHeight / 2 + kSmall);
    rect.height = kSmall;
    rect.width = std::max(0.f, rect.width - m_valueWidth);
    return rect;
}

bool Slider::OnMouse(const MouseEvent& event)
{
    if (!Visible() || !Enabled() || event.action == MouseAction::Wheel)
        return false;
    if (event.action == MouseAction::Down && Bounds().Contains(event.position))
        m_dragging = true;
    if (!m_dragging)
        return false;
    const auto track = Track();
    if (track.width > 0)
    {
        const auto ratio = std::clamp((event.position.x - track.x) / track.width, 0.f, 1.f);
        SetValue(std::lerp(Minimum(), Maximum(), static_cast<double>(ratio)));
    }
    Invalidate();
    if (event.action == MouseAction::Up)
    {
        m_dragging = false;
        if (onDragCompleted)
            onDragCompleted(Value());
    }
    return true;
}

void Slider::CancelInput() noexcept
{
    m_dragging = false;
    Control::CancelInput();
}

Size Slider::OnMeasure(Size available)
{
    const auto factor = TextScaleScope::Factor();
    m_valueWidth = kValueWidth * factor;
    m_valueHeight = kCheck * factor;
    return {std::min(kPickerWidth * factor, available.width), std::max(kSliderHeight, m_valueHeight * 2 + kGap)};
}

void Slider::Draw(Canvas& canvas, const Theme& theme)
{
    const auto track = Track();
    const float x = track.x + track.width * Fraction();
    const auto accent = Enabled() ? theme.accent : theme.disabledText;
    canvas.Rounded(track, kFocus, theme.controlBorder);
    canvas.Rounded({track.x, track.y, x - track.x, track.height}, kFocus, accent);
    // 密集刻度按整步抽样，绘制成本只与轨道宽度有关。
    const auto steps = (Maximum() - Minimum()) / Step();
    const double stride = std::max(1.0, std::ceil(steps / std::max(1.f, track.width / kGap)));
    for (double i = 0; i < steps; i += stride)
        canvas.Fill({track.x + track.width * static_cast<float>(i / steps), track.y + kInset, kStroke, kSmall},
                    theme.controlBorder);
    canvas.Fill({track.x + track.width, track.y + kInset, kStroke, kSmall}, theme.controlBorder);
    const Rect thumb{x - kCheck / 2, track.y + (track.height - kCheck) / 2, kCheck, kCheck};
    canvas.Rounded(thumb, kCheck / 2, theme.popup, theme.controlBorder, kStroke);
    const float dot = m_dragging ? kGap : Hovered() ? kLargeThumb : kThumb;
    canvas.Rounded(Center(thumb, dot, dot), dot / 2, accent);
    const auto label = std::format(L"{:.8g}", Value());
    canvas.Label(
        label,
        {track.x + track.width + kInset, thumb.y + (thumb.height - m_valueHeight) / 2, m_valueWidth, m_valueHeight},
        {kBody, true}, Enabled() ? theme.text : theme.disabledText);
    if (m_dragging)
    {
        const auto bounds = Bounds();
        const float width = std::min(bounds.width, std::max(kButtonMin, m_valueWidth));
        const Rect bubble{std::clamp(x - width / 2, bounds.x, bounds.x + (bounds.width - width)), bounds.y, width,
                          std::max(kSection, m_valueHeight)};
        canvas.Rounded(bubble, kRadius, theme.popup, theme.controlBorder, kStroke);
        canvas.Label(label, bubble, {kCaption, true}, theme.text);
    }
}

NumberBox::NumberBox(double minimum, double maximum, double step, double value)
    : RangeControl(minimum, maximum, step, value)
{
    labels::kNumberBox.Bind(*this);
}

HRESULT NumberBox::Commit(std::wstring_view text)
{
    std::string digits;
    for (auto ch : text)
    {
        if (ch > 127)
            return E_INVALIDARG;
        digits.push_back(static_cast<char>(ch));
    }
    double value{};
    const auto end = digits.data() + digits.size();
    auto parsed = std::from_chars(digits.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value) || value < Minimum() ||
        value > Maximum())
        return E_INVALIDARG;
    m_edit.clear();
    m_invalid = false;
    Invalidate();
    return SetValue(value);
}

void NumberBox::CancelInput() noexcept
{
    m_edit.clear();
    m_invalid = false;
    Control::CancelInput();
}

bool NumberBox::OnChar(wchar_t ch)
{
    if (!Enabled() || !Visible())
        return false;
    if (ch == L'\b' && !m_edit.empty())
        m_edit.pop_back();
    else if (((ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L'-') && m_edit.size() < 24)
        m_edit.push_back(ch);
    else
        return false;
    m_invalid = false;
    Invalidate();
    return true;
}

bool NumberBox::OnKey(const KeyEvent& event)
{
    if (!Enabled() || !Visible() || !event.down)
        return false;
    if (event.key == VK_ESCAPE)
    {
        CancelInput();
        return true;
    }
    if (event.key == VK_RETURN && !m_edit.empty())
    {
        m_invalid = FAILED(Commit(m_edit));
        Invalidate();
        return true;
    }
    if (RangeControl::OnKey(event))
    {
        CancelInput();
        return true;
    }
    return false;
}

void NumberBox::Invoke(const Point* point)
{
    if (point && point->x >= Bounds().x + Bounds().width - kButton)
    {
        CancelInput();
        Nudge(point->y < Bounds().y + Bounds().height / 2);
    }
}

Size NumberBox::OnMeasure(Size available)
{
    return {std::min(available.width, kComboMin * TextScaleScope::Factor()),
            std::max(kRow, kCheck * TextScaleScope::Factor() + 2 * kSmall)};
}

void NumberBox::Draw(Canvas& canvas, const Theme& theme)
{
    auto rect = Bounds();
    const auto text = Enabled() ? theme.text : theme.disabledText;
    canvas.Rounded(rect, kRadius, Surface(theme), m_invalid ? theme.error.icon : theme.controlBorder, kStroke);
    rect.width -= kButton;
    canvas.Label(m_edit.empty() ? std::format(L"{:.10g}", Value()) : m_edit + L"|", Inset(rect, kInset, 0), {kBody},
                 text);
    Rect arrow{rect.x + rect.width, rect.y, kButton, rect.height / 2};
    canvas.Fill({arrow.x, arrow.y, kStroke, rect.height}, theme.cardBorder);
    Icon(canvas, L"\uE70E", arrow, Value() == Maximum() ? theme.disabledText : text, kCaption);
    arrow.y += arrow.height;
    Icon(canvas, L"\uE70D", arrow, Value() == Minimum() ? theme.disabledText : text, kCaption);
}
} // namespace gp::ui::framework
