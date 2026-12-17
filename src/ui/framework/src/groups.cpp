#include <gp/ui/framework/controls/navigation_view.h>
#include <gp/ui/framework/controls/settings_expander.h>

#include "control_drawing.h"

#include <utility>

namespace gp::ui::framework
{
using namespace metrics;
using namespace drawing;

RadioButtons::RadioButtons(std::vector<Choice> items, size_t selected)
    : m_items(std::move(items)), m_indicator(static_cast<float>(selected < m_items.size() ? selected : 0)),
      m_selected(selected < m_items.size() ? selected : 0)
{
    SetFocusable(!m_items.empty());
}

HRESULT RadioButtons::Select(size_t index)
{
    if (index >= m_items.size())
        return E_INVALIDARG;
    if (m_selected == index)
        return S_FALSE;
    m_selected = index;
    m_indicator.Start(static_cast<float>(index));
    Invalidate();
    if (onChanged)
        onChanged(index);
    return S_OK;
}

bool RadioButtons::OnKey(const KeyEvent& event)
{
    if (!Enabled() || !Visible() || m_items.empty())
        return false;
    const bool next = event.key == VK_DOWN || event.key == VK_RIGHT;
    if (!next && event.key != VK_UP && event.key != VK_LEFT)
        return Control::OnKey(event);
    if (event.down)
        Select((m_selected + (next ? 1 : m_items.size() - 1)) % m_items.size());
    return true;
}

bool RadioButtons::OnMouse(const MouseEvent& event)
{
    if (Bounds().Contains(event.position))
    {
        const auto row = static_cast<size_t>((event.position.y - Bounds().y) / kRow);
        if (row != m_hot)
        {
            m_hot = row;
            Invalidate();
        }
    }
    return Control::OnMouse(event);
}

void RadioButtons::Invoke(const Point* point)
{
    if (point)
        Select(m_hot);
}

Size RadioButtons::OnMeasure(Size available)
{
    return {std::min(kItemWidth, available.width), static_cast<float>(m_items.size()) * kRow};
}

Rect RadioButtons::Row(size_t index) const noexcept
{
    auto rect = Bounds();
    rect.y += static_cast<float>(index) * kRow;
    rect.height = kRow;
    return rect;
}

Rect RadioButtons::FocusRect() const noexcept
{
    return Row(m_selected);
}

void RadioButtons::Draw(Canvas& canvas, const Theme& theme)
{
    for (size_t i = 0; i < m_items.size(); ++i)
    {
        const auto row = Row(i);
        const bool active = i == Selected();
        const auto ring = Rect{row.x + kGap, row.y + (row.height - kCheck) / 2, kCheck, kCheck};
        const bool hot = Hovered() && m_hot == i;
        const auto fill = !Enabled()                                          ? theme.disabledFill
                          : hot || (KeyboardFocused() && active && Pressed()) ? Surface(theme, active)
                          : active                                            ? theme.accent
                                                                              : theme.controlFill;
        canvas.Rounded(ring, kCheck / 2, fill, active ? theme.cardBorder : theme.controlBorder, kStroke);
        if (active)
            canvas.Rounded(Center(ring, kGap, kGap), kGap / 2, Enabled() ? theme.onAccent : theme.disabledText);
        constexpr float indent = kGap * 2 + kCheck;
        canvas.Label(m_items[i].text, {row.x + indent, row.y, row.width - indent, row.height}, {kBody},
                     Enabled() ? theme.text : theme.disabledText);
    }
}

void NavigationView::Draw(Canvas& canvas, const Theme& theme)
{
    const auto text = Enabled() ? theme.text : theme.disabledText;
    for (size_t i = 0; i < m_items.size(); ++i)
    {
        const auto row = Row(i);
        if (i == Selected() || (Hovered() && m_hot == i))
        {
            const bool pressed = Pressed() && (Hovered() ? m_hot == i : i == Selected());
            canvas.Rounded(Inset(row, 0, kStroke), kRadius,
                           pressed                   ? theme.controlPressed
                           : Hovered() && m_hot == i ? theme.controlHover
                                                     : theme.selection);
        }
        Icon(canvas, m_items[i].icon, {row.x + kInset, row.y, kIcon, row.height}, text);
        constexpr float indent = kInset * 2 + kIcon;
        canvas.Label(m_items[i].text, {row.x + indent, row.y, row.width - indent - kGap, row.height}, {kBody}, text);
    }
    if (!m_items.empty())
        canvas.Rounded({Bounds().x, Bounds().y + m_indicator.Value() * kRow + (kRow - kIcon) / 2, kIndicator, kIcon},
                       kIndicator / 2, Enabled() ? theme.accent : theme.disabledText);
}

SettingsCard::SettingsCard(std::wstring icon, std::wstring title, std::wstring description)
    : m_icon(std::move(icon)), m_title(std::move(title)), m_description(std::move(description))
{
    SetAccessibleName(m_title);
    SetFocusable(false);
}

void SettingsCard::SetDescription(std::wstring description)
{
    if (m_description != description)
    {
        m_description = std::move(description);
        Invalidate();
    }
}

SettingsExpander::SettingsExpander(std::wstring icon, std::wstring title, std::wstring description)
    : SettingsCard(std::move(icon), std::move(title), std::move(description))
{
    SetFocusable(true);
}

void SettingsExpander::SetExpanded(bool expanded) noexcept
{
    m_expanded = expanded;
    if (!Children().empty())
        Children().front()->SetVisible(expanded);
    Invalidate();
}

void SettingsExpander::Invoke(const Point*)
{
    SetExpanded(!m_expanded);
}

Rect SettingsCard::ActionRect() const noexcept
{
    const auto rect = Bounds();
    return {rect.x, rect.y, rect.width, m_headerHeight};
}

Size SettingsCard::OnMeasure(Size available)
{
    const float inner = std::max(0.0f, available.width - 2 * kPadding);
    const auto child = Element::OnMeasure({Expandable() ? inner : inner / 2, available.height});
    m_right = Expandable() ? kIcon : std::min(inner / 2, child.width);
    m_headerHeight = Expandable() ? kCard : std::max(kCard, child.height + 2 * kInset);
    const float extra = Open() && child.height > 0 ? child.height + 2 * kPadding : 0;
    return {std::min(available.width, kItemWidth * 2 + m_right), m_headerHeight + extra};
}

void SettingsCard::OnArrange(Rect bounds)
{
    if (Children().empty())
        return;
    const auto height = Children().front()->DesiredSize().height;
    if (Expandable())
        Element::OnArrange({bounds.x + kPadding, bounds.y + m_headerHeight + kPadding,
                            std::max(0.0f, bounds.width - 2 * kPadding), height});
    else
        Element::OnArrange(
            {bounds.x + bounds.width - kPadding - m_right, bounds.y + (m_headerHeight - height) / 2, m_right, height});
}

void SettingsCard::Draw(Canvas& canvas, const Theme& theme)
{
    canvas.Rounded(Bounds(), kCardRadius, theme.cardBackground, theme.cardBorder, kStroke);
    if (Expandable() && (Hovered() || Pressed()))
        canvas.Rounded(ActionRect(), kCardRadius, Pressed() ? theme.controlPressed : theme.selection);
    const auto rect = Inset(ActionRect(), kPadding, 0);
    const auto text = Enabled() ? theme.text : theme.disabledText;
    Icon(canvas, m_icon, {rect.x, rect.y, kSection, rect.height}, text, kSubtitle);
    const float start = m_icon.empty() ? 0 : kSection + kInset;
    Rect label{rect.x + start, rect.y, rect.width - start - m_right - kGap, rect.height};
    if (!m_description.empty())
    {
        label.y += (label.height - kCheck * 2) / 2;
        label.height = kCheck;
        auto detail = label;
        detail.y += kCheck;
        canvas.Label(m_description, detail, {kCaption}, Enabled() ? theme.textSecondary : theme.disabledText);
    }
    canvas.Label(m_title, label, {kBody}, text);
    if (Expandable())
    {
        Icon(canvas, Open() ? L"\uE70E" : L"\uE70D", {rect.x + rect.width - kIcon, rect.y, kIcon, rect.height}, text,
             kCaption);
        if (Open())
            canvas.Fill({Bounds().x, rect.y + rect.height, Bounds().width, kStroke}, theme.cardBorder);
    }
}
} // namespace gp::ui::framework
