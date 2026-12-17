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

    const auto drawSurface = [&](Rect rect, float radius, bool capsuleMode) {
        if (m_appearance.effect == PreviewEffect::Acrylic)
        {
            canvas.PushClip(rect);
            wallpaper(true);
            canvas.PopClip();
        }
        const Color fill = m_appearance.effect == PreviewEffect::Transparent ? Color{} : m_appearance.tint;
        if (capsuleMode)
        {
            const Color stroke = m_appearance.borderColor.a > 0 ? m_appearance.borderColor : Color{};
            const float strokeWidth = m_appearance.borderColor.a > 0 ? kStroke : 0.0f;
            canvas.Rounded(rect, radius, fill, stroke, strokeWidth);
        }
        else
        {
            if (m_appearance.effect != PreviewEffect::Transparent)
            {
                canvas.Fill(rect, fill);
            }
            if (!m_appearance.hideBorder)
            {
                canvas.Fill({rect.x, rect.y, rect.width, kStroke}, theme.controlBorder);
            }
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

    if (m_appearance.shape == PreviewShape::FullWidth)
    {
        const Rect bar{area.x, area.y + area.height - height, area.width, height};
        drawSurface(bar, 0.0f, false);
        drawAppIcons(bar);
        return;
    }

    const float margin = std::clamp(m_appearance.floatMargin, 0.0f, std::max(0.0f, area.height - height));
    const float radius = std::clamp(m_appearance.cornerRadius, 0.0f, height * 0.5f);
    const float barY = area.y + area.height - height - margin;
    const float dockWidth = std::min(std::max(0.0f, area.width - 2.0f * kSection), 5.0f * kButton + 2.0f * kPadding);
    const Rect mainCapsule{area.x + (area.width - dockWidth) * 0.5f, barY, dockWidth, height};

    drawSurface(mainCapsule, radius, true);
    drawAppIcons(mainCapsule);

    if (m_appearance.shape == PreviewShape::SegmentedCapsule)
    {
        const float rightSpace = area.width - (mainCapsule.x - area.x + dockWidth) - kPadding * 2.0f;
        const float trayWidth = std::min(88.0f, std::max(0.0f, rightSpace));
        if (trayWidth >= 44.0f)
        {
            const Rect trayCapsule{area.x + area.width - trayWidth - kPadding, barY, trayWidth, height};
            drawSurface(trayCapsule, radius, true);
            const Rect dotSlot{trayCapsule.x + kInset, trayCapsule.y, kGap, trayCapsule.height};
            const Rect dot = drawing::Center(dotSlot, kGap, kGap);
            canvas.Rounded(dot, kGap * 0.5f, theme.textSecondary);
            const float clockAreaWidth = std::max(0.0f, trayCapsule.width - kInset - kPadding - kInset);
            const Rect clockSlot{trayCapsule.x + kInset + kPadding, trayCapsule.y, clockAreaWidth, trayCapsule.height};
            const float clockWidth = std::min(36.0f, std::max(0.0f, trayCapsule.width - 40.0f));
            const Rect clock = drawing::Center(clockSlot, clockWidth, kGap);
            canvas.Rounded(clock, kSmall, theme.text);
        }
    }
}
} // namespace gp::ui::framework
