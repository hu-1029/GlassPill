#pragma once

namespace gp::ui::framework::metrics
{
// 尺寸均为 DIP。圆形半径由实际边长计算。
inline constexpr float kStroke = 1, kFocus = 2, kSmall = 4, kGap = 8, kInset = 12, kPadding = 16, kSection = 24;
inline constexpr float kRadius = 4, kCardRadius = 8;
inline constexpr float kTitle = 28, kSubtitle = 20, kBody = 14, kCaption = 12, kIcon = 16;
inline constexpr float kButton = 32, kButtonMin = 80, kComboMin = 144, kRow = 36, kCard = 68;
inline constexpr float kCheck = 20, kTrack = 40, kThumb = 12, kLargeThumb = 14, kIndicator = 3;
inline constexpr float kItemWidth = 208, kInfoHeight = 52, kHeader = 40, kCaptionReserved = 168;
inline constexpr float kPageWidth = 1040, kPageHeight = 760, kSidebar = 212;
inline constexpr float kSliderHeight = 60, kValueWidth = 56, kPickerWidth = 312, kPreviewHeight = 144;
inline constexpr unsigned kRecentCount = 6;
inline constexpr unsigned kPopupRows = 8;
inline constexpr float kTransitionSeconds = 0.15f;
} // namespace gp::ui::framework::metrics
