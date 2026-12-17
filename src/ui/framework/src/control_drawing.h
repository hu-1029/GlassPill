#pragma once
#include <gp/ui/framework/element.h>
#include <gp/ui/framework/metrics.h>

#include <algorithm>

namespace gp::ui::framework::drawing
{
inline Rect Inset(Rect rect, float x, float y) noexcept
{
    return {rect.x + x, rect.y + y, std::max(0.0f, rect.width - x * 2), std::max(0.0f, rect.height - y * 2)};
}

inline Rect Center(Rect rect, float width, float height) noexcept
{
    return {rect.x + (rect.width - width) / 2, rect.y + (rect.height - height) / 2, width, height};
}

inline void Icon(Canvas& canvas, std::wstring_view glyph, Rect rect, Color color, float size = metrics::kIcon)
{
    canvas.Label(glyph, rect, {size, true, false, false, false, true}, color);
}
} // namespace gp::ui::framework::drawing
