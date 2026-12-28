#include <gp/ui/framework/controls/effect_preview.h>

#include "control_drawing.h"
#include "control_text.h"

#include <algorithm>

namespace gp::ui::framework
{
using namespace metrics;
EffectPreview::EffectPreview()
{
    labels::kEffectPreview.Bind(*this);
}

void EffectPreview::SetEffect(PreviewEffect effect, Color tint) noexcept
{
    m_appearance.effect = effect;
    m_appearance.tint = tint;
    Invalidate();
}

void EffectPreview::SetAppearance(const PreviewAppearance& appearance) noexcept
{
    m_appearance = appearance;
    Invalidate();
}

Size EffectPreview::OnMeasure(Size available)
{
    return {std::min(available.width, kPageWidth), kPreviewHeight};
}

void EffectPreview::OnRender(Canvas& canvas, const Theme& theme)
{
    const auto area = Bounds();
    const auto height = std::min(kHeader, area.height);
    const auto wallpaper = [&](bool blur) {
        canvas.Fill(area, theme.info.icon);
        const auto hill = [&](float position, float level, Color color) {
            const float diameter = std::max(area.width * 0.78f, area.height);
            Rect circle{area.x + position * area.width - diameter / 2, area.y + level * area.height, diameter,
                        diameter};
            if (!blur)
            {
                canvas.Rounded(circle, diameter / 2, color);
                return;
            }
            // 对各层轮廓做多次扩边采样，近似模糊，避免预览依赖真实桌面或引擎。
            for (int i = 6; i >= -6; --i)
            {
                const float spread = static_cast<float>(i) * kFocus;
                color.a = static_cast<uint8_t>(255 / (i + 7));
                canvas.Rounded(drawing::Inset(circle, -spread, -spread), diameter / 2 + spread, color);
            }
        };
        hill(0.22f, 0.14f, theme.accentHover);
        hill(0.87f, 0.28f, theme.success.icon);
        hill(0.48f, 0.52f, theme.accentPressed);
    };

    const auto drawSurface = [&](Rect rect) {
        if (m_appearance.effect == PreviewEffect::Acrylic)
        {
            canvas.PushClip(rect);
            wallpaper(true);
            canvas.PopClip();
        }
        if (m_appearance.effect != PreviewEffect::Transparent)
        {
            canvas.Fill(rect, m_appearance.tint);
        }
        if (!m_appearance.hideBorder)
        {
            canvas.Fill({rect.x, rect.y, rect.width, kStroke}, theme.controlBorder);
        }
    };

    const auto drawAppIcons = [&](Rect bar) {
        auto icon = drawing::Center(bar, kCheck, kCheck);
        icon.x -= 2 * kButton;
        for (auto color : {theme.popup, theme.accent, theme.warning.icon, theme.success.icon, theme.error.icon})
        {
            canvas.Rounded(icon, kRadius, color, theme.controlBorder, kStroke);
            icon.x += kButton;
        }
    };

    wallpaper(false);

    const Rect bar{area.x, area.y + area.height - height, area.width, height};
    drawSurface(bar);
    drawAppIcons(bar);
}
} // namespace gp::ui::framework
