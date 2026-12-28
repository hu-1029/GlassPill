#pragma once

// 注册表路径：HKCU\Software\GlassPill\TaskbarTransparency
// 使用方：features/taskbar_transparency、engine/dwm（复用 TaskbarEffect）、
//         apps/settings（透明任务栏设置页 pages/taskbar_transparency）
//
// 依赖铁律 R7：本文件内所有已发布设置键名、类型与枚举值一经发布即冻结，新增项只能追加。

#include <gp/base/config/setting.h>
#include <gp/base/config/value.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace gp::contracts::settings
{

/// 旧版任务栏形态。仅保留存储契约，客户端忽略形态和对应的几何设置。
enum class TaskbarShape : uint32_t
{
    FullWidth = 0U,
    CapsuleDock = 1U,
    SegmentedCapsule = 2U,
};

/// 任务栏背景材质效果（底层值冻结，禁止重排）。
enum class TaskbarEffect : uint32_t
{
    SystemDefault = 0U,
    Transparent = 1U,
    SolidColor = 2U,
    Acrylic = 3U,
    Blur = 4U, // 旧版存储值，读取后统一使用亚克力。
};

[[nodiscard]] constexpr TaskbarEffect NormalizeTaskbarEffect(TaskbarEffect effect) noexcept
{
    return effect == TaskbarEffect::Blur ? TaskbarEffect::Acrylic : effect;
}

/// 任务栏运行状态枚举（可直接作为固定长度数组下标使用；底层值冻结，禁止重排）。
enum class TaskbarState : uint32_t
{
    Desktop = 0U,
    Maximized = 1U,
    StartOpen = 2U,
    SearchOpen = 3U,
    TaskViewOpen = 4U,
};

/// TaskbarState 枚举状态总数（用于按状态索引数组定长）。
inline constexpr size_t kTaskbarStateCount = 5U;

/// 校验任务栏形态枚举是否在已定义范围内；越界时由 ConfigStore 回退默认值。
[[nodiscard]] constexpr bool IsValidTaskbarShape(const TaskbarShape& value) noexcept
{
    return static_cast<uint32_t>(value) <= static_cast<uint32_t>(TaskbarShape::SegmentedCapsule);
}

/// 校验任务栏材质效果枚举是否在已定义范围内；越界时由 ConfigStore 回退默认值。
[[nodiscard]] constexpr bool IsValidTaskbarEffect(const TaskbarEffect& value) noexcept
{
    return static_cast<uint32_t>(value) <= static_cast<uint32_t>(TaskbarEffect::Blur);
}

/// 校验任务栏状态枚举是否在已定义范围内；永不失败。
[[nodiscard]] constexpr bool IsValidTaskbarState(TaskbarState value) noexcept
{
    return static_cast<uint32_t>(value) < static_cast<uint32_t>(kTaskbarStateCount);
}

namespace taskbar_transparency
{

/// 透明任务栏功能设置分区名（对应注册表子键 HKCU\Software\GlassPill\TaskbarTransparency）。
inline constexpr std::wstring_view kSection = L"TaskbarTransparency";

/// 椭圆胶囊圆角半径允许范围（单位 DIP；>= 半高时呈现标准半圆端头椭圆胶囊）。
inline constexpr uint32_t kCapsuleCornerRadiusMin = 0U;
inline constexpr uint32_t kCapsuleCornerRadiusMax = 48U;

/// 椭圆胶囊距屏幕底边悬浮间隙允许范围（单位 DIP）。
inline constexpr uint32_t kCapsuleFloatMarginMin = 0U;
inline constexpr uint32_t kCapsuleFloatMarginMax = 16U;

/// 椭圆胶囊左右包裹图标内边距允许范围（单位 DIP）。
inline constexpr uint32_t kCapsuleHorizontalPaddingMin = 4U;
inline constexpr uint32_t kCapsuleHorizontalPaddingMax = 36U;

/// 状态切换过渡动画时长允许范围（单位毫秒）。
inline constexpr uint32_t kTransitionMsMin = 0U;
inline constexpr uint32_t kTransitionMsMax = 1000U;

[[nodiscard]] constexpr uint32_t ClampCapsuleCornerRadius(const uint32_t& value) noexcept
{
    return std::clamp(value, kCapsuleCornerRadiusMin, kCapsuleCornerRadiusMax);
}

[[nodiscard]] constexpr bool ValidateCapsuleCornerRadius(const uint32_t& value) noexcept
{
    return value <= kCapsuleCornerRadiusMax;
}

[[nodiscard]] constexpr uint32_t ClampCapsuleFloatMargin(const uint32_t& value) noexcept
{
    return std::clamp(value, kCapsuleFloatMarginMin, kCapsuleFloatMarginMax);
}

[[nodiscard]] constexpr bool ValidateCapsuleFloatMargin(const uint32_t& value) noexcept
{
    return value <= kCapsuleFloatMarginMax;
}

[[nodiscard]] constexpr uint32_t ClampCapsuleHorizontalPadding(const uint32_t& value) noexcept
{
    return std::clamp(value, kCapsuleHorizontalPaddingMin, kCapsuleHorizontalPaddingMax);
}

[[nodiscard]] constexpr bool ValidateCapsuleHorizontalPadding(const uint32_t& value) noexcept
{
    return value >= kCapsuleHorizontalPaddingMin && value <= kCapsuleHorizontalPaddingMax;
}

[[nodiscard]] constexpr uint32_t ClampTransitionMs(const uint32_t& value) noexcept
{
    return std::clamp(value, kTransitionMsMin, kTransitionMsMax);
}

[[nodiscard]] constexpr bool ValidateTransitionMs(const uint32_t& value) noexcept
{
    return value <= kTransitionMsMax;
}

/// 透明任务栏功能开关。
inline constexpr base::config::Setting<bool> kEnabled{kSection, L"Enabled", true};

/// 以下六个键仅保留旧版契约，当前版本不再读写。
inline constexpr base::config::Setting<TaskbarShape> kShape = {
    kSection,
    L"Shape",
    TaskbarShape::FullWidth,
    &IsValidTaskbarShape,
};

/// 处于椭圆胶囊模式时，当前显示器存在最大化窗口是否自动舒展为标准全宽任务栏。
inline constexpr base::config::Setting<bool> kExpandToFullOnMaximize{kSection, L"ExpandToFullOnMaximize", true};

/// 椭圆胶囊圆角半径（默认 24 DIP，clamp 0–48；仅胶囊形态下生效）。
inline constexpr base::config::Setting<uint32_t> kCapsuleCornerRadius = {
    kSection, L"CapsuleCornerRadius", 24U, &ValidateCapsuleCornerRadius, &ClampCapsuleCornerRadius,
};

/// 椭圆胶囊距屏幕底边悬浮间隙（默认 4 DIP，clamp 0–16；仅胶囊形态下生效）。
inline constexpr base::config::Setting<uint32_t> kCapsuleFloatMargin = {
    kSection, L"CapsuleFloatMargin", 4U, &ValidateCapsuleFloatMargin, &ClampCapsuleFloatMargin,
};

/// 椭圆胶囊左右两端包裹图标的内边距（默认 12 DIP，clamp 4–36；仅胶囊形态下生效）。
inline constexpr base::config::Setting<uint32_t> kCapsuleHorizontalPadding = {
    kSection, L"CapsuleHorizontalPadding", 12U, &ValidateCapsuleHorizontalPadding, &ClampCapsuleHorizontalPadding,
};

/// 椭圆胶囊 1px 玻璃高光描边颜色（默认 0x33FFFFFF，alpha=0 时无描边；仅胶囊形态下生效）。
inline constexpr base::config::Setting<base::config::Color> kCapsuleBorderColor = {
    kSection,
    L"CapsuleBorderColor",
    base::config::ColorFromArgb(0x33FFFFFFU),
};

// ---------------------------------------------------------------------------
// 按状态区分的材质、颜色与覆盖开关（键名规则："<State>.Effect" / ".Color" / ".Override"）
// ---------------------------------------------------------------------------

/// 桌面空闲状态材质效果（默认全透明）。
inline constexpr base::config::Setting<TaskbarEffect> kDesktopEffect = {
    kSection,
    L"Desktop.Effect",
    TaskbarEffect::Transparent,
    &IsValidTaskbarEffect,
};

/// 桌面空闲状态色调（默认全透明黑 0x00000000）。
inline constexpr base::config::Setting<base::config::Color> kDesktopColor = {
    kSection,
    L"Desktop.Color",
    base::config::ColorFromArgb(0x00000000U),
};

/// 桌面基准状态覆盖开关（作为基准状态默认始终启用）。
inline constexpr base::config::Setting<bool> kDesktopOverride{kSection, L"Desktop.Override", true};

/// 窗口最大化默认沿用系统材质，由 Windows 跟随浅色或深色主题。
inline constexpr base::config::Setting<TaskbarEffect> kMaximizedEffect = {
    kSection,
    L"Maximized.Effect",
    TaskbarEffect::SystemDefault,
    &IsValidTaskbarEffect,
};

/// 窗口最大化状态色调（默认半透明深灰 0xCC202020）。
inline constexpr base::config::Setting<base::config::Color> kMaximizedColor = {
    kSection,
    L"Maximized.Color",
    base::config::ColorFromArgb(0xCC202020U),
};

/// 窗口最大化状态是否使用独立外观覆盖桌面配置（默认 true）。
inline constexpr base::config::Setting<bool> kMaximizedOverride{kSection, L"Maximized.Override", true};

/// 开始菜单打开状态材质效果。
inline constexpr base::config::Setting<TaskbarEffect> kStartOpenEffect = {
    kSection,
    L"StartOpen.Effect",
    TaskbarEffect::Acrylic,
    &IsValidTaskbarEffect,
};

/// 开始菜单打开状态色调。
inline constexpr base::config::Setting<base::config::Color> kStartOpenColor = {
    kSection,
    L"StartOpen.Color",
    base::config::ColorFromArgb(0xCC202020U),
};

/// 开始菜单打开状态是否单独覆盖（默认 false，沿用 Desktop 效果）。
inline constexpr base::config::Setting<bool> kStartOpenOverride{kSection, L"StartOpen.Override", false};

/// 搜索面板打开状态材质效果。
inline constexpr base::config::Setting<TaskbarEffect> kSearchOpenEffect = {
    kSection,
    L"SearchOpen.Effect",
    TaskbarEffect::Acrylic,
    &IsValidTaskbarEffect,
};

/// 搜索面板打开状态色调。
inline constexpr base::config::Setting<base::config::Color> kSearchOpenColor = {
    kSection,
    L"SearchOpen.Color",
    base::config::ColorFromArgb(0xCC202020U),
};

/// 搜索面板打开状态是否单独覆盖（默认 false，沿用 Desktop 效果）。
inline constexpr base::config::Setting<bool> kSearchOpenOverride{kSection, L"SearchOpen.Override", false};

/// 任务视图打开状态材质效果。
inline constexpr base::config::Setting<TaskbarEffect> kTaskViewOpenEffect = {
    kSection,
    L"TaskViewOpen.Effect",
    TaskbarEffect::Acrylic,
    &IsValidTaskbarEffect,
};

/// 任务视图打开状态色调。
inline constexpr base::config::Setting<base::config::Color> kTaskViewOpenColor = {
    kSection,
    L"TaskViewOpen.Color",
    base::config::ColorFromArgb(0xCC202020U),
};

/// 任务视图打开状态是否单独覆盖（默认 false，沿用 Desktop 效果）。
inline constexpr base::config::Setting<bool> kTaskViewOpenOverride{kSection, L"TaskViewOpen.Override", false};

// ---------------------------------------------------------------------------
// 其他外观与过渡参数
// ---------------------------------------------------------------------------

/// 是否隐藏任务栏顶部分割线。
inline constexpr base::config::Setting<bool> kHideBorder{kSection, L"HideBorder", true};

/// 是否应用到多显示器副屏任务栏。
inline constexpr base::config::Setting<bool> kApplyToSecondary{kSection, L"ApplyToSecondary", true};

/// 状态切换过渡动画时长（默认 167 ms，clamp 0–1000）。
inline constexpr base::config::Setting<uint32_t> kTransitionMs = {
    kSection, L"TransitionMs", 167U, &ValidateTransitionMs, &ClampTransitionMs,
};

// ---------------------------------------------------------------------------
// 按状态查询设置描述符的编译期辅助函数
// ---------------------------------------------------------------------------

/// 根据任务栏状态返回对应的材质效果设置描述符；越界状态安全回退至 Desktop。
[[nodiscard]] constexpr const base::config::Setting<TaskbarEffect>& EffectSetting(TaskbarState state) noexcept
{
    switch (state)
    {
    case TaskbarState::Desktop:
        return kDesktopEffect;
    case TaskbarState::Maximized:
        return kMaximizedEffect;
    case TaskbarState::StartOpen:
        return kStartOpenEffect;
    case TaskbarState::SearchOpen:
        return kSearchOpenEffect;
    case TaskbarState::TaskViewOpen:
        return kTaskViewOpenEffect;
    default:
        return kDesktopEffect;
    }
}

/// 根据任务栏状态返回对应的颜色设置描述符；越界状态安全回退至 Desktop。
[[nodiscard]] constexpr const base::config::Setting<base::config::Color>& ColorSetting(TaskbarState state) noexcept
{
    switch (state)
    {
    case TaskbarState::Desktop:
        return kDesktopColor;
    case TaskbarState::Maximized:
        return kMaximizedColor;
    case TaskbarState::StartOpen:
        return kStartOpenColor;
    case TaskbarState::SearchOpen:
        return kSearchOpenColor;
    case TaskbarState::TaskViewOpen:
        return kTaskViewOpenColor;
    default:
        return kDesktopColor;
    }
}

/// 根据任务栏状态返回对应的独立覆盖开关描述符；越界状态安全回退至 Desktop。
[[nodiscard]] constexpr const base::config::Setting<bool>& OverrideSetting(TaskbarState state) noexcept
{
    switch (state)
    {
    case TaskbarState::Desktop:
        return kDesktopOverride;
    case TaskbarState::Maximized:
        return kMaximizedOverride;
    case TaskbarState::StartOpen:
        return kStartOpenOverride;
    case TaskbarState::SearchOpen:
        return kSearchOpenOverride;
    case TaskbarState::TaskViewOpen:
        return kTaskViewOpenOverride;
    default:
        return kDesktopOverride;
    }
}

} // namespace taskbar_transparency

} // namespace gp::contracts::settings
