#include <gp/base/core/scope.h>
#include <gp/base/math/visual.h>
#include <gp/ui/framework/element.h>

#include "automation.h"
#include "control_text.h"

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
    return base::math::Box{x, y, x + width, y + height}.Contains(point.x, point.y);
}

HRESULT Element::AddChild(std::unique_ptr<Element> child) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, !child || !CanAddChild());
    child->ClearFocus();
    m_children.push_back(std::move(child));
    m_children.back()->m_parent = this;
    OnChildAdded(*m_children.back());
    Invalidate();
    return S_OK;
}
CATCH_RETURN()

void Element::ClearChildren() noexcept
{
    m_children.clear();
    Invalidate();
}

std::wstring_view Element::AccessibleName() const noexcept
{
    // 语言切换不会重建控件树。仅默认名称随语言变化，显式设置的名称由调用方管理。
    if (m_defaultName)
        return m_defaultName->Resolve(m_name);
    return m_name;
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
        if (!visible && !IsOverlay())
            if (auto* popup = Overlay())
                popup->Dismiss();
        m_visible = visible;
        if (!visible)
        {
            ClearFocus();
            UpdateHover(nullptr);
        }
        Invalidate();
    }
}

void Element::SetFocusable(bool focusable) noexcept
{
    m_focusable = focusable;
    if (!focusable && m_focused)
        ClearFocus();
}

HWND Element::Window() const noexcept
{
    return m_parent ? m_parent->Window() : m_window;
}

void Element::SetEnabled(bool enabled) noexcept
{
    if (enabled != m_enabled)
    {
        if (!enabled)
            if (auto* popup = Overlay())
                popup->Dismiss();
        m_enabled = enabled;
        if (!enabled)
        {
            ClearFocus();
            CancelInput();
            UpdateHover(nullptr);
        }
        Invalidate();
    }
}

bool Element::Enabled() const noexcept
{
    return m_enabled && (!m_parent || m_parent->Enabled());
}

void Element::UpdateHover(Element* hit) noexcept
{
    const bool hovered = this == hit && Enabled();
    if (hovered != m_hovered)
    {
        m_hovered = hovered;
        OnHover(hovered);
    }
    for (const auto& child : m_children)
        child->UpdateHover(hit);
}

Element* Element::Overlay() noexcept
{
    if (!Visible())
        return nullptr;
    if (m_overlay)
        return this;
    for (const auto& child : m_children)
        if (auto* overlay = child->Overlay())
            return overlay;
    return nullptr;
}

bool Element::MoveFocus(bool reverse) noexcept
{
    // 深度优先，跳过整棵不可用子树。记录首尾使正反向均可环绕。
    Element* first = nullptr;
    Element* last = nullptr;
    Element* target = nullptr;
    const auto visit = [&](auto&& self, Element& node) -> void {
        if (!node.m_visible || !node.m_enabled)
            return;
        if (node.m_focusable)
        {
            if (!first)
                first = &node;
            if (reverse && node.m_focused)
                target = last;
            if (!reverse && last && last->m_focused)
                target = &node;
            last = &node;
        }
        for (const auto& child : node.m_children)
            self(self, *child);
    };
    auto* overlay = Overlay();
    visit(visit, overlay ? *overlay : *this);
    if (!target)
        target = reverse ? last : first;
    return target && target->Focus(true);
}

void Element::ShowKeyboardFocus() noexcept
{
    if (m_focused && !m_keyboard)
    {
        m_keyboard = true;
        Invalidate();
    }
}

bool Element::Focus(bool keyboard) noexcept
{
    if (!m_focusable)
        return false;
    auto* root = this;
    for (auto* node = this; node; node = node->m_parent)
    {
        if (!node->Visible() || !node->m_enabled)
            return false;
        root = node;
    }
    const bool changed = !m_focused;
    if (changed)
    {
        if (auto* overlay = root->Overlay())
        {
            auto* ancestor = this;
            while (ancestor && ancestor != overlay)
                ancestor = ancestor->Parent();
            if (!ancestor)
                overlay->Dismiss();
        }
        root->ClearFocus();
    }
    m_focused = true;
    m_keyboard = keyboard;
    if (keyboard)
        for (auto* parent = m_parent; parent; parent = parent->m_parent)
        {
            if (parent->IsOverlay())
                break;
            parent->BringIntoView(m_bounds);
        }
    Invalidate();
    if (changed)
        RaiseAutomationFocus(*this);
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
        node->CancelInput();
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
        if (!child->IsOverlay())
            child->Render(canvas, theme);
    if (!m_parent && !IsOverlay())
        if (auto* overlay = Overlay())
            overlay->Render(canvas, theme);
}

Element* Element::HitTest(Point point) noexcept
{
    if (!m_visible || !m_bounds.Contains(point))
        return nullptr;
    if (!m_parent && !IsOverlay())
        if (auto* overlay = Overlay())
            if (auto* hit = overlay->HitTest(point))
                return hit;
    // 后绘制的子项覆盖前面的子项，父级裁剪也限制命中范围。
    for (auto it = m_children.rbegin(); it != m_children.rend(); ++it)
        if (!(*it)->IsOverlay())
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
    const auto measure = [&](bool vertical) {
        auto area = available;
        (vertical ? area.height : area.width) = kUnbounded;
        float length = 0, breadth = 0, gap = 0;
        for (const auto& child : Children())
        {
            const auto size = child->Measure(area);
            if (!child->Visible())
                continue;
            length += gap + (vertical ? size.height : size.width);
            breadth = std::max(breadth, vertical ? size.width : size.height);
            gap = m_spacing;
        }
        return vertical ? Size{breadth, length} : Size{length, breadth};
    };
    auto size = measure(m_orientation == Orientation::Vertical);
    m_stacked = m_orientation == Orientation::Adaptive && size.width > available.width;
    return m_stacked ? measure(true) : size;
}

void StackPanel::OnArrange(Rect bounds)
{
    for (const auto& child : Children())
    {
        const auto size = child->DesiredSize();
        if (m_orientation == Orientation::Vertical || m_stacked)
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

void ScrollViewer::BringIntoView(Rect rect) noexcept
{
    const auto viewport = Bounds();
    const float top = rect.y - viewport.y;
    const float bottom = top + rect.height - viewport.height;
    const float distance = top < 0 || rect.height > viewport.height ? top : std::max(0.0f, bottom);
    m_target = m_offset = std::clamp(m_offset + distance, 0.0f, m_extent);
    Invalidate();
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
