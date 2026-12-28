#pragma once

// 任务栏 XAML 元素规则草案（所有与 Windows Build 相关的选择器集中隔离在此）。
// Build 26300 按真实样本校准；其他 Build 尚无采集证据，保留草案并明确待补采。

#include <gp/engine/xaml/rule.h>

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace gp::features::taskbar_transparency::rules
{

/// 支持的最低 Windows 11 Build（22H2 22621）。
inline constexpr uint32_t kMinSupportedBuild = 22621U;

/// 22H2 / 23H2 规则组覆盖的最高 Build（含 22621 / 22631 及 24H2 之前服务分支；待 B11 校准）。
inline constexpr uint32_t kBuild23H2Max = 26099U;

/// 24H2 及以上规则组起始 Build（含 26100 / 25H2 及后续版本；待 B11 校准）。
inline constexpr uint32_t kBuild24H2Min = 26100U;

/// 各规则稳定 ID（供 RuleEngine::UpdateValues 与命中统计统一引用，跨 Build 保持不变）。
inline constexpr std::wstring_view kRuleIdBackgroundFill = L"taskbar.background_fill";
inline constexpr std::wstring_view kRuleIdBackgroundStroke = L"taskbar.background_stroke";
inline constexpr std::wstring_view kRuleIdScreenEdgeStroke = L"taskbar.screen_edge_stroke";

/// 备选选择器表（当主层级选择器在特定 Build 上 0 命中时，供 B09-S3 / B11 校准验证使用）。
struct FallbackSelectors
{
    /// 背景填充备选选择器（待 B11 校准）。
    std::wstring_view backgroundFill;

    /// 顶部分割线备选选择器（待 B11 校准）。
    std::wstring_view backgroundStroke;

    /// 26300 实测的屏幕边缘线；旧规则组没有该规则。
    std::wstring_view screenEdgeStroke{};
};

/// 隐藏元素的默认不透明度动作（Opacity = 0.0）。
inline constexpr std::array<engine::xaml::PropertyAction, 1> kHideOpacityActions{{
    {engine::xaml::PropertyId::Opacity, 0.0},
}};

// ---------------------------------------------------------------------------
// 规则组一：Windows 11 22H2 (22621) / 23H2 (22631)（待 B11 校准）
// ---------------------------------------------------------------------------

inline constexpr std::array<engine::xaml::ElementRule, 2> kTaskbarRulesBuild22621{{
    // 使用自定义材质时隐藏原生背景。
    // 待 B11 校准；备选选择器：*#BackgroundFill。
    engine::xaml::ElementRule{
        .id = kRuleIdBackgroundFill,
        .selector = L"Taskbar.TaskbarBackground > Grid > Rectangle#BackgroundFill",
        .minBuild = kMinSupportedBuild,
        .maxBuild = kBuild23H2Max,
        .actions = kHideOpacityActions,
    },
    // 根据隐藏边框设置处理顶部分割线。
    // 待 B11 校准；备选选择器：*#BackgroundStroke。
    engine::xaml::ElementRule{
        .id = kRuleIdBackgroundStroke,
        .selector = L"Taskbar.TaskbarBackground > Grid > Rectangle#BackgroundStroke",
        .minBuild = kMinSupportedBuild,
        .maxBuild = kBuild23H2Max,
        .actions = kHideOpacityActions,
    },
}};

/// 22621 / 22631 规则组对应的备选选择器（待 B11 校准）。
inline constexpr FallbackSelectors kFallbackSelectorsBuild22621{
    .backgroundFill = L"*#BackgroundFill",
    .backgroundStroke = L"*#BackgroundStroke",
};

// ---------------------------------------------------------------------------
// 规则组二：Windows 11 24H2 (26100) 及以上（暂时内容相同，结构独立；待 B11 校准）
// ---------------------------------------------------------------------------

inline constexpr std::array<engine::xaml::ElementRule, 2> kTaskbarRulesBuild26100{{
    // 使用自定义材质时隐藏原生背景。
    // 待 B11 校准；备选选择器：*#BackgroundFill。
    engine::xaml::ElementRule{
        .id = kRuleIdBackgroundFill,
        .selector = L"Taskbar.TaskbarBackground > Grid > Rectangle#BackgroundFill",
        .minBuild = kBuild24H2Min,
        .maxBuild = 0U,
        .actions = kHideOpacityActions,
    },
    // 根据隐藏边框设置处理顶部分割线。
    // 待 B11 校准；备选选择器：*#BackgroundStroke。
    engine::xaml::ElementRule{
        .id = kRuleIdBackgroundStroke,
        .selector = L"Taskbar.TaskbarBackground > Grid > Rectangle#BackgroundStroke",
        .minBuild = kBuild24H2Min,
        .maxBuild = 0U,
        .actions = kHideOpacityActions,
    },
}};

/// 26100 及以上规则组对应的备选选择器（待 B11 校准）。
inline constexpr FallbackSelectors kFallbackSelectorsBuild26100{
    .backgroundFill = L"*#BackgroundFill",
    .backgroundStroke = L"*#BackgroundStroke",
};

inline constexpr std::array<engine::xaml::ElementRule, 3> kTaskbarRulesBuild26300{{
    {kRuleIdBackgroundFill,
     L"Taskbar.TaskbarFrame#TaskbarFrame > Grid#RootGrid > Taskbar.TaskbarBackground#BackgroundControl > Grid > "
     L"Rectangle#BackgroundFill",
     26300U, 26300U, kHideOpacityActions},
    {kRuleIdBackgroundStroke,
     L"Taskbar.TaskbarFrame#TaskbarFrame > Grid#RootGrid > Taskbar.TaskbarBackground#BackgroundControl > Grid > "
     L"Rectangle#BackgroundStroke",
     26300U, 26300U, kHideOpacityActions},
    {kRuleIdScreenEdgeStroke, L"Taskbar.TaskbarFrame#TaskbarFrame > Grid#RootGrid > Rectangle#ScreenEdgeStroke", 26300U,
     26300U, kHideOpacityActions},
}};

inline constexpr FallbackSelectors kFallbackSelectorsBuild26300{
    kTaskbarRulesBuild26300[0].selector,
    kTaskbarRulesBuild26300[1].selector,
    kTaskbarRulesBuild26300[2].selector,
};

/// 按系统 Build 选择对应的任务栏 XAML 规则草案组；低于最低支持 Build 时返回空视图。
[[nodiscard]] constexpr std::span<const engine::xaml::ElementRule> GetTaskbarRulesForBuild(uint32_t build) noexcept
{
    if (build == 26300U)
    {
        return kTaskbarRulesBuild26300;
    }
    if (build >= kBuild24H2Min)
    {
        return kTaskbarRulesBuild26100;
    }
    if (build >= kMinSupportedBuild)
    {
        return kTaskbarRulesBuild22621;
    }
    return {};
}

/// 按系统 Build 选择对应的备选选择器集合（待 B11 校准）。
[[nodiscard]] constexpr const FallbackSelectors& GetFallbackSelectorsForBuild(uint32_t build) noexcept
{
    if (build == 26300U)
    {
        return kFallbackSelectorsBuild26300;
    }
    if (build >= kBuild24H2Min)
    {
        return kFallbackSelectorsBuild26100;
    }
    return kFallbackSelectorsBuild22621;
}

} // namespace gp::features::taskbar_transparency::rules
