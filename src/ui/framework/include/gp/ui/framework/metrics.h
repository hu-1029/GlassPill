#pragma once

#include <algorithm>
#include <cmath>

namespace gp::ui::framework::metrics
{
// 尺寸均为 DIP。圆形半径由实际边长计算。
inline constexpr float kStroke = 1, kFocus = 2, kSmall = 4, kGap = 8, kInset = 12, kPadding = 16, kSection = 24;
inline constexpr float kRadius = 8, kCardRadius = 14, kCardPadding = 19;
inline constexpr float kTitle = 26, kBrand = 21, kSubtitle = 18, kBody = 14, kButtonText = 13, kCaption = 12,
                       kIcon = 16;
inline constexpr float kButton = 35, kButtonMin = 80, kComboMin = 144, kRow = 36, kCard = 60;
inline constexpr float kCheck = 20, kTrack = 38, kTrackHeight = 22, kThumb = 12, kLargeThumb = 14, kIndicator = 3;
inline constexpr float kNavRow = 44, kNavIcon = 19, kCompactRail = 62;
inline constexpr float kToggleHeight = 32;
inline constexpr float kItemWidth = 208, kInfoHeight = 52, kHeader = 40, kCaptionReserved = 168;
inline constexpr float kPageWidth = 1040, kPageHeight = 760, kSidebar = 212;
inline constexpr float kSliderHeight = 60, kValueWidth = 56, kPickerWidth = 312, kPreviewHeight = 144;
inline constexpr unsigned kRecentCount = 6;
inline constexpr unsigned kPopupRows = 8;
inline constexpr float kTransitionSeconds = 0.15f;

struct PageLayout
{
    float rail, margin, content;
};

[[nodiscard]] constexpr PageLayout Page(float width) noexcept
{
    const float rail = width <= 850 ? kCompactRail : width <= 1050 ? 170.f : std::clamp(width * 0.17f, 200.f, 260.f);
    const float margin = std::clamp(width * 0.034f, 23.f, 62.f);
    return {rail, margin, std::clamp(width - rail - 2 * margin, 0.f, 1280.f)};
}

// 文字放大只在当前窗口的一次测量和绘制期间生效。嵌套绘制、弹层和异常返回均恢复原值。
class TextScaleScope
{
  public:
    explicit TextScaleScope(float factor) noexcept : m_previous(s_factor)
    {
        s_factor = std::isfinite(factor) && factor >= 1 && factor <= 2.25f ? factor : 1.f;
    }
    ~TextScaleScope() noexcept
    {
        s_factor = m_previous;
    }
    TextScaleScope(const TextScaleScope&) = delete;
    TextScaleScope& operator=(const TextScaleScope&) = delete;
    [[nodiscard]] static float Factor() noexcept
    {
        return s_factor;
    }

  private:
    inline static thread_local float s_factor = 1;
    float m_previous;
};
} // namespace gp::ui::framework::metrics
