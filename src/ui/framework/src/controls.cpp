#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/controls/check_box.h>
#include <gp/ui/framework/controls/info_bar.h>
#include <gp/ui/framework/controls/text_block.h>

#include "control_drawing.h"
#include "text_layout.h"

#include <utility>

namespace gp::ui::framework
{
using namespace metrics;
using namespace drawing;

Control::Control() noexcept
{
    SetFocusable(true);
}

void Control::OnHover(bool hovered) noexcept
{
    if (m_hovered != hovered)
    {
        m_hovered = hovered;
        Invalidate();
    }
}

void Control::CancelInput() noexcept
{
    m_down = false;
    m_key = 0;
    Invalidate();
}

bool Control::OnMouse(const MouseEvent& event)
{
    if (!Enabled() || !Visible() || event.action == MouseAction::Wheel)
        return false;
    const bool inside = ActionRect().Contains(event.position);
    OnHover(inside);
    if (event.action == MouseAction::Down && inside)
    {
        m_down = true;
        m_key = 0;
        Invalidate();
        return true;
    }
    if (event.action == MouseAction::Up && m_down)
    {
        m_down = false;
        Invalidate();
        if (inside)
            Invoke(&event.position);
        return true;
    }
    return inside || m_down;
}

bool Control::OnKey(const KeyEvent& event)
{
    if (!Enabled() || !Visible() || (event.key != VK_SPACE && event.key != VK_RETURN))
        return false;
    if (event.down)
    {
        if (!m_key && !m_down)
        {
            m_key = event.key;
            Invalidate();
        }
    }
    else if (m_key == event.key)
    {
        m_key = 0;
        Invalidate();
        Invoke(nullptr);
    }
    return true;
}

Color Control::Surface(const Theme& theme, bool accent) const noexcept
{
    if (!Enabled())
        return theme.disabledFill;
    if (accent)
        return Pressed() ? theme.accentPressed : Hovered() ? theme.accentHover : theme.accent;
    return Pressed() ? theme.controlPressed : Hovered() ? theme.controlHover : theme.controlFill;
}

void Control::OnRender(Canvas& canvas, const Theme& theme)
{
    Draw(canvas, theme);
    if (KeyboardFocused())
    {
        canvas.Rounded(FocusRect(), kRadius, {}, theme.background, kFocus + kFocus);
        canvas.Rounded(FocusRect(), kRadius, {}, theme.focus, kFocus);
    }
}

TextBlock::TextBlock(std::wstring text, TextLevel level, bool wrap, bool ellipsis)
    : m_text(std::move(text)),
      m_style{level == TextLevel::Title      ? kTitle
              : level == TextLevel::Brand    ? kBrand
              : level == TextLevel::Subtitle ? kSubtitle
              : level == TextLevel::Caption  ? kCaption
                                             : kBody,
              false, wrap, ellipsis,
              level == TextLevel::Title || level == TextLevel::Subtitle || level == TextLevel::Brand},
      m_secondary(level == TextLevel::Caption)
{
    SetAccessibleName(m_text);
}

void TextBlock::SetText(std::wstring text)
{
    m_text = std::move(text);
    SetAccessibleName(m_text);
    Invalidate();
}

Size TextBlock::OnMeasure(Size available)
{
    return MeasureText(m_text, available, m_style);
}

void TextBlock::OnRender(Canvas& canvas, const Theme& theme)
{
    canvas.Label(m_text, Bounds(), m_style,
                 !Enabled()    ? theme.disabledText
                 : m_secondary ? theme.textSecondary
                               : theme.text);
}

Button::Button(std::wstring text, ButtonStyle style) : m_text(std::move(text)), m_style(style)
{
    SetAccessibleName(m_text);
}
HyperlinkButton::HyperlinkButton(std::wstring text) : Button(std::move(text), ButtonStyle::Link) {}

Size Button::OnMeasure(Size available)
{
    const auto label =
        MeasureText(m_defaultName ? AccessibleName() : std::wstring_view(m_text),
                    {std::max(0.f, available.width - 2 * kGap), available.height}, {kButtonText, true, true, false});
    return {std::min(available.width, std::max(kButtonMin, label.width + 2 * kPadding)),
            std::max(kButton, label.height + 2 * kSmall)};
}

void Button::Invoke(const Point*)
{
    if (onClick)
        onClick();
}

void Button::Draw(Canvas& canvas, const Theme& theme)
{
    const bool accent = m_style == ButtonStyle::Accent;
    const bool link = m_style == ButtonStyle::Link;
    if (!link)
    {
        const auto fill = accent && Enabled() ? (Pressed()   ? theme.primaryPressed
                                                 : Hovered() ? theme.primaryHover
                                                             : theme.primary)
                                              : Surface(theme);
        canvas.Rounded(Bounds(), kRadius, fill, theme.cardBorder, kStroke);
    }
    else if (Hovered() || Pressed())
        canvas.Rounded(Bounds(), kRadius, Pressed() ? theme.controlPressed : theme.controlHover);
    const Color text = !Enabled() ? theme.disabledText : link ? theme.link : accent ? theme.onPrimary : theme.text;
    canvas.Label(m_defaultName ? AccessibleName() : std::wstring_view(m_text), Inset(Bounds(), kGap, 0),
                 {kButtonText, true, true, false}, text);
}

ToggleSwitch::ToggleSwitch(std::wstring label, bool checked)
    : m_label(std::move(label)), m_checked(checked), m_thumb(checked ? 1.0f : 0.0f)
{
    SetAccessibleName(m_label);
}

void ToggleSwitch::SetChecked(bool checked)
{
    if (m_checked != checked)
    {
        m_checked = checked;
        m_thumb.Start(checked ? 1.0f : 0.0f);
        Invalidate();
        if (onChanged)
            onChanged(checked);
    }
}

void ToggleSwitch::Invoke(const Point*)
{
    SetChecked(!Checked());
}
bool ToggleSwitch::OnAdvance(float seconds)
{
    return m_thumb.Advance(seconds);
}

Size ToggleSwitch::OnMeasure(Size available)
{
    const float fixed = MarkWidth() + 2 * kSmall + (m_label.empty() ? 0 : kGap);
    const auto label = m_label.empty()
                           ? Size{}
                           : MeasureText(m_label, {std::max(0.f, available.width - fixed), available.height},
                                         {kBody, false, true, false});
    return {std::min(available.width, fixed + label.width), std::max(kToggleHeight, label.height + 2 * kSmall)};
}

void ToggleSwitch::Draw(Canvas& canvas, const Theme& theme)
{
    auto rect = Inset(Bounds(), kSmall, 0);
    const float height = MarkWidth() == kTrack ? kTrackHeight : kCheck;
    DrawMark(canvas, {rect.x, rect.y + (rect.height - height) / 2, MarkWidth(), height}, theme);
    if (m_label.empty())
        return;
    rect.x += MarkWidth() + kGap;
    rect.width -= MarkWidth() + kGap;
    constexpr TextStyle style{kBody, false, true, false};
    const auto label = MeasureText(m_label, {std::max(0.f, rect.width), rect.height}, style);
    canvas.Label(m_label, Center(rect, rect.width, label.height), style, Enabled() ? theme.text : theme.disabledText);
}

void ToggleSwitch::DrawMark(Canvas& canvas, Rect rect, const Theme& theme)
{
    canvas.Rounded(rect, rect.height / 2, Surface(theme, Checked()), Checked() ? theme.cardBorder : theme.controlBorder,
                   kStroke);
    const float diameter = Pressed() ? kIcon : Hovered() ? kLargeThumb : kThumb;
    const float center = rect.x + rect.height / 2 + (rect.width - rect.height) * m_thumb.Value();
    canvas.Rounded({center - diameter / 2, rect.y + (rect.height - diameter) / 2, diameter, diameter}, diameter / 2,
                   !Enabled()  ? theme.disabledText
                   : Checked() ? theme.onAccent
                               : theme.textSecondary);
}

void CheckBox::DrawMark(Canvas& canvas, Rect rect, const Theme& theme)
{
    canvas.Rounded(rect, kRadius, Surface(theme, Checked()), Checked() ? theme.cardBorder : theme.controlBorder,
                   kStroke);
    if (Checked())
        Icon(canvas, L"\uE73E", rect, Enabled() ? theme.onAccent : theme.disabledText, kBody);
}

InfoBar::InfoBar(Severity severity, std::wstring message) : m_severity(severity), m_message(std::move(message))
{
    SetAccessibleName(m_message);
}

void InfoBar::SetMessage(Severity severity, std::wstring message)
{
    m_severity = severity;
    m_message = std::move(message);
    SetAccessibleName(m_message);
    Invalidate();
}

Size InfoBar::OnMeasure(Size available)
{
    constexpr float padding = kPadding * 2 + kIcon + kInset;
    const auto label =
        MeasureText(m_message, {std::max(0.0f, available.width - padding), available.height}, {kBody, false, true});
    return {label.width + padding, std::max(kInfoHeight, label.height + kInset * 2)};
}

void InfoBar::OnRender(Canvas& canvas, const Theme& theme)
{
    auto status = theme.info;
    auto glyph = L"\uE946";
    switch (m_severity)
    {
    case Severity::Info:
        break;
    case Severity::Success:
        status = theme.success;
        glyph = L"\uE73E";
        break;
    case Severity::Warning:
        status = theme.warning;
        glyph = L"\uE7BA";
        break;
    case Severity::Error:
        status = theme.error;
        glyph = L"\uEA39";
        break;
    }
    canvas.Rounded(Bounds(), kRadius, status.fill, theme.cardBorder, kStroke);
    auto rect = Inset(Bounds(), kPadding, kInset);
    Icon(canvas, glyph, {rect.x, rect.y, kIcon, rect.height}, status.icon);
    rect.x += kIcon + kInset;
    rect.width = std::max(0.0f, rect.width - kIcon - kInset);
    const float height = MeasureText(m_message, {rect.width, rect.height}, {kBody, false, true}).height;
    canvas.Label(m_message, Center(rect, rect.width, height), {kBody, false, true}, theme.text);
}
} // namespace gp::ui::framework
