#include <gp/ui/framework/controls/navigation_view.h>
#include <gp/ui/framework/controls/settings_expander.h>

#include "control_drawing.h"
#include "text_layout.h"

#include <utility>

namespace gp::ui::framework
{
using namespace metrics;
using namespace drawing;

namespace
{
constexpr TextStyle kChoiceText{kBody, false, true, false};
constexpr float kRadioIndent = kGap * 2 + kCheck;
constexpr float kNavIndent = kInset * 2 + kNavIcon;

float ChoiceHeight(const std::vector<Choice>& items, float width, float minimum)
{
    if (width > 0)
        for (const auto& item : items)
            minimum = std::max(minimum, MeasureText(item.text, {width, 1.e6f}, kChoiceText).height + 2 * kGap);
    return minimum;
}

void ChoiceLabel(Canvas& canvas, const Choice& choice, Rect area, Color text)
{
    if (area.width <= 0)
        return;
    const auto size = MeasureText(choice.text, {area.width, area.height}, kChoiceText);
    canvas.Label(choice.text, Center(area, area.width, size.height), kChoiceText, text);
}
} // namespace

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
    if (KeyboardFocused())
        for (auto* parent = Parent(); parent; parent = parent->Parent())
            parent->BringIntoView(Row(index));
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
        const auto row = RowAt(event.position);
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
    const auto width = std::min(kItemWidth * TextScaleScope::Factor(), available.width);
    m_rowHeight = ChoiceHeight(m_items, width - kRadioIndent, kRow);
    return {width, static_cast<float>(m_items.size()) * m_rowHeight};
}

size_t RadioButtons::RowAt(Point point) const noexcept
{
    return Bounds().Contains(point)
               ? std::min(m_items.size(), static_cast<size_t>((point.y - Bounds().y) / m_rowHeight))
               : m_items.size();
}

Rect RadioButtons::Row(size_t index) const noexcept
{
    auto rect = Bounds();
    rect.y += static_cast<float>(index) * m_rowHeight;
    rect.height = m_rowHeight;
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
        ChoiceLabel(canvas, m_items[i], {row.x + kRadioIndent, row.y, row.width - kRadioIndent, row.height},
                    Enabled() ? theme.text : theme.disabledText);
    }
}

Size NavigationView::OnMeasure(Size available)
{
    m_rowHeight =
        available.width <= kCompactRail ? kNavRow : ChoiceHeight(m_items, available.width - kNavIndent - kGap, kNavRow);
    return {available.width, static_cast<float>(m_items.size()) * m_rowHeight};
}

void NavigationView::Draw(Canvas& canvas, const Theme& theme)
{
    for (size_t i = 0; i < m_items.size(); ++i)
    {
        const auto row = Row(i);
        const bool selected = i == Selected();
        const bool hot = Hovered() && m_hot == i;
        if (selected || hot)
            canvas.Rounded(Inset(row, 0, kStroke), kRadius,
                           selected    ? theme.selection
                           : Pressed() ? theme.controlPressed
                                       : theme.controlHover);
        const auto text = !Enabled() ? theme.disabledText : selected ? theme.selectedText : theme.text;
        const bool narrow = row.width <= kCompactRail;
        const auto icon =
            narrow ? Center(row, kNavIcon, row.height) : Rect{row.x + kInset, row.y, kNavIcon, row.height};
        Icon(canvas, m_items[i].icon, icon, text, kNavIcon);
        if (!narrow)
            ChoiceLabel(canvas, m_items[i], {row.x + kNavIndent, row.y, row.width - kNavIndent - kGap, row.height},
                        text);
    }
    if (!m_items.empty())
        canvas.Rounded({Bounds().x + kSmall,
                        Bounds().y + m_indicator.Value() * m_rowHeight + (m_rowHeight - kNavIcon) / 2, kIndicator,
                        kNavIcon},
                       kIndicator / 2, Enabled() ? theme.selectedText : theme.disabledText);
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
    const float inner = std::max(0.f, available.width - 2 * kCardPadding);
    const auto child = Element::OnMeasure({inner, available.height});
    const float room = std::max(0.f, inner - (m_icon.empty() ? 0 : kSection + kInset));
    m_right = Expandable() ? kIcon : std::min(inner, child.width);
    const auto measure = [&](float width) {
        m_labelWidth = std::max(0.f, width);
        const Size area{m_labelWidth, available.height};
        m_titleHeight = MeasureText(m_title, area, {kBody, false, true, false}).height;
        m_detailHeight =
            m_description.empty() ? 0 : MeasureText(m_description, area, {kCaption, false, true, false}).height;
    };
    measure(room - (m_right > 0 ? m_right + kInset : 0));
    // 优先允许说明换行。标题列放不下约八个正文字，或说明被挤成多行时改用整行。
    const float scale = TextScaleScope::Factor();
    m_stacked = !Expandable() && m_right > 0 &&
                (m_labelWidth < 8 * kBody * scale ||
                 (m_right > room / 3 && m_titleHeight + m_detailHeight > 5 * kBody * scale));
    if (m_stacked)
        measure(room);
    const float text = m_titleHeight + (m_detailHeight > 0 ? kSmall + m_detailHeight : 0);
    const float controls = Expandable() || m_stacked ? 0.f : child.height;
    m_headerHeight = std::max(kCard, std::max(text, controls) + 2 * kInset);
    const float extra = Open() && child.height > 0 ? child.height + 2 * kCardPadding
                        : m_stacked                ? child.height + kInset
                                                   : 0;
    return {available.width, m_headerHeight + extra};
}

void SettingsCard::OnArrange(Rect bounds)
{
    if (Children().empty())
        return;
    const auto height = Children().front()->DesiredSize().height;
    if (Expandable())
        Element::OnArrange({bounds.x + kCardPadding, bounds.y + m_headerHeight + kCardPadding,
                            std::max(0.0f, bounds.width - 2 * kCardPadding), height});
    else
        Element::OnArrange({bounds.x + bounds.width - kCardPadding - m_right,
                            bounds.y + (m_stacked ? m_headerHeight : (m_headerHeight - height) / 2), m_right, height});
}

void SettingsCard::Draw(Canvas& canvas, const Theme& theme)
{
    canvas.Rounded(Bounds(), kCardRadius, theme.cardBackground, theme.cardBorder, kStroke);
    if (Expandable() && (Hovered() || Pressed()))
        canvas.Rounded(ActionRect(), kCardRadius, Pressed() ? theme.controlPressed : theme.controlHover);
    const auto rect = Inset(ActionRect(), kCardPadding, 0);
    const auto text = Enabled() ? theme.text : theme.disabledText;
    Icon(canvas, m_icon, {rect.x, rect.y, kSection, rect.height}, text, kSubtitle);
    const float start = m_icon.empty() ? 0 : kSection + kInset;
    const float height = m_titleHeight + (m_detailHeight > 0 ? kSmall + m_detailHeight : 0);
    Rect label{rect.x + start, rect.y + (rect.height - height) / 2, m_labelWidth, m_titleHeight};
    canvas.Label(m_title, label, {kBody, false, true, false}, text);
    if (m_detailHeight > 0)
    {
        label.y += m_titleHeight + kSmall;
        label.height = m_detailHeight;
        canvas.Label(m_description, label, {kCaption, false, true, false},
                     Enabled() ? theme.textSecondary : theme.disabledText);
    }
    if (Expandable())
    {
        Icon(canvas, Open() ? L"\uE70E" : L"\uE70D", {rect.x + rect.width - kIcon, rect.y, kIcon, rect.height}, text,
             kCaption);
        if (Open())
            canvas.Fill({Bounds().x, rect.y + rect.height, Bounds().width, kStroke}, theme.cardBorder);
    }
}
} // namespace gp::ui::framework
