#include <gp/base/core/scope.h>
#include <gp/ui/framework/element.h>

#include <wil/result.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace gp::ui::framework
{
namespace
{
constexpr float kUnbounded = std::numeric_limits<float>::infinity();
}

bool Rect::Contains(Point point) const noexcept
{
    return point.x >= x && point.y >= y && point.x < x + width && point.y < y + height;
}

HRESULT Element::AddChild(std::unique_ptr<Element> child) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, !child || !CanAddChild());
    child->ClearFocus();
    m_children.push_back(std::move(child));
    m_children.back()->m_parent = this;
    Invalidate();
    return S_OK;
}
CATCH_RETURN()

void Element::ClearChildren() noexcept
{
    m_children.clear();
    Invalidate();
}

void Element::Invalidate() const noexcept
{
    if (m_parent)
        m_parent->Invalidate();
    else if (m_window)
        ::InvalidateRect(m_window, nullptr, FALSE);
}

void Element::SetVisible(bool visible) noexcept
{
    if (m_visible != visible)
    {
        m_visible = visible;
        if (!visible)
            ClearFocus();
        Invalidate();
    }
}

void Element::SetFocusable(bool focusable) noexcept
{
    m_focusable = focusable;
    if (!focusable && m_focused)
        ClearFocus();
}

bool Element::Focus() noexcept
{
    if (!m_focusable)
        return false;
    auto* root = this;
    for (auto* node = this; node; node = node->m_parent)
    {
        if (!node->Visible())
            return false;
        root = node;
    }
    root->ClearFocus();
    m_focused = true;
    Invalidate();
    return true;
}

Element* Element::Focused() noexcept
{
    if (m_focused)
        return this;
    for (const auto& child : m_children)
        if (auto* focused = child->Focused())
            return focused;
    return nullptr;
}

void Element::ClearFocus() noexcept
{
    if (auto* node = Focused())
    {
        node->m_focused = false;
        Invalidate();
    }
}

Size Element::Measure(Size available)
{
    m_desired = m_visible ? OnMeasure(available) : Size{};
    return m_desired;
}

Size Element::OnMeasure(Size available)
{
    Size desired{};
    for (const auto& child : m_children)
    {
        const auto size = child->Measure(available);
        desired.width = std::max(desired.width, size.width);
        desired.height = std::max(desired.height, size.height);
    }
    return desired;
}

void Element::Arrange(Rect bounds)
{
    m_bounds = m_visible ? bounds : Rect{};
    if (m_visible)
        OnArrange(bounds);
}

void Element::OnArrange(Rect bounds)
{
    for (const auto& child : m_children)
        child->Arrange(bounds);
}

void Element::Render(Canvas& canvas, const Theme& theme)
{
    if (!m_visible || m_bounds.width <= 0 || m_bounds.height <= 0)
        return;
    canvas.PushClip(m_bounds);
    GP_SCOPE_EXIT
    {
        canvas.PopClip();
    };
    OnRender(canvas, theme);
    for (const auto& child : m_children)
        child->Render(canvas, theme);
}

Element* Element::HitTest(Point point) noexcept
{
    if (!m_visible || !m_bounds.Contains(point))
        return nullptr;
    // 后绘制的子项覆盖前面的子项，父级裁剪也限制命中范围。
    for (auto it = m_children.rbegin(); it != m_children.rend(); ++it)
        if (auto* hit = (*it)->HitTest(point))
            return hit;
    return this;
}

bool Element::Advance(float seconds)
{
    if (!m_visible)
        return false;
    bool active = OnAdvance(seconds);
    for (const auto& child : m_children)
        active |= child->Advance(seconds);
    return active;
}

StackPanel::StackPanel(Orientation orientation, float spacing) noexcept
    : m_orientation(orientation), m_spacing(std::max(0.0f, spacing))
{
}

Size StackPanel::OnMeasure(Size available)
{
    const bool vertical = m_orientation == Orientation::Vertical;
    (vertical ? available.height : available.width) = kUnbounded;
    float length = 0, breadth = 0, gap = 0;
    for (const auto& child : Children())
    {
        const auto size = child->Measure(available);
        if (!child->Visible())
            continue;
        length += gap + (vertical ? size.height : size.width);
        breadth = std::max(breadth, vertical ? size.width : size.height);
        gap = m_spacing;
    }
    return vertical ? Size{breadth, length} : Size{length, breadth};
}

void StackPanel::OnArrange(Rect bounds)
{
    for (const auto& child : Children())
    {
        const auto size = child->DesiredSize();
        if (m_orientation == Orientation::Vertical)
        {
            child->Arrange({bounds.x, bounds.y, bounds.width, size.height});
            if (child->Visible())
                bounds.y += size.height + m_spacing;
        }
        else
        {
            child->Arrange({bounds.x, bounds.y, size.width, bounds.height});
            if (child->Visible())
                bounds.x += size.width + m_spacing;
        }
    }
}

Grid::Grid(size_t columns) noexcept : m_columns(std::max<size_t>(1, columns)) {}

size_t Grid::Rows() const noexcept
{
    size_t count = 0;
    for (const auto& child : Children())
        if (child->Visible())
            ++count;
    return count ? 1 + (count - 1) / m_columns : 0;
}

Size Grid::OnMeasure(Size available)
{
    const float columns = static_cast<float>(m_columns);
    const float rows = static_cast<float>(Rows());
    const auto cell = Element::OnMeasure({available.width / columns, available.height / std::max(1.0f, rows)});
    return {cell.width * columns, cell.height * rows};
}

void Grid::OnArrange(Rect bounds)
{
    const float width = bounds.width / static_cast<float>(m_columns);
    const float height = bounds.height / static_cast<float>(std::max<size_t>(1, Rows()));
    size_t index = 0;
    for (const auto& child : Children())
    {
        child->Arrange({bounds.x + static_cast<float>(index % m_columns) * width,
                        bounds.y + static_cast<float>(index / m_columns) * height, width, height});
        if (child->Visible())
            ++index;
    }
}

Size ScrollViewer::OnMeasure(Size available)
{
    auto desired = Element::OnMeasure({available.width, kUnbounded});
    desired.height = std::min(available.height, desired.height);
    return desired;
}

void ScrollViewer::OnArrange(Rect bounds)
{
    const float height = Children().empty() ? 0 : Children().front()->DesiredSize().height;
    m_extent = std::max(0.0f, height - bounds.height);
    m_target = std::min(m_target, m_extent);
    m_offset = std::min(m_offset, m_extent);
    bounds.y -= m_offset;
    bounds.height += m_extent;
    Element::OnArrange(bounds);
}

bool ScrollViewer::OnMouse(const MouseEvent& event)
{
    if (event.action != MouseAction::Wheel)
        return false;
    const float target = std::clamp(m_target + event.wheelDelta, 0.0f, m_extent);
    if (target == m_target)
        return false;
    m_target = target;
    Invalidate();
    return true;
}

bool ScrollViewer::OnAdvance(float seconds)
{
    if (m_target == m_offset)
        return false;
    // 按耗时衰减，避免不同刷新率影响滚动速度。末帧吸附以停止计时。
    m_offset += (m_target - m_offset) * (1.0f - std::exp(-20.0f * seconds));
    if (std::abs(m_target - m_offset) < 0.01f)
        m_offset = m_target;
    return m_offset != m_target;
}
} // namespace gp::ui::framework
