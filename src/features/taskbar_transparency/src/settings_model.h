#pragma once

// 透明任务栏内部设置模型（纯数据结构）及从 ConfigStore 加载与默认继承逻辑。

#include <gp/base/config/config_store.h>
#include <gp/base/config/value.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/engine/dwm/effect.h>

#include <array>
#include <cstddef>
#include <cstdint>

namespace gp::features::taskbar_transparency
{

/// 椭圆胶囊任务栏几何与玻璃描边参数（仅在 CapsuleDock / SegmentedCapsule 形态下生效）。
struct CapsuleMetrics
{
    uint32_t cornerRadius = contracts::settings::taskbar_transparency::kCapsuleCornerRadius.defaultValue;
    uint32_t floatMargin = contracts::settings::taskbar_transparency::kCapsuleFloatMargin.defaultValue;
    uint32_t horizontalPadding = contracts::settings::taskbar_transparency::kCapsuleHorizontalPadding.defaultValue;
    base::config::Color borderColor = contracts::settings::taskbar_transparency::kCapsuleBorderColor.defaultValue;

    [[nodiscard]] constexpr bool operator==(const CapsuleMetrics&) const noexcept = default;
};

/// 单个任务栏运行状态对应的外观配置与独立覆盖标记。
struct StateSettings
{
    /// 是否独立覆盖 Desktop 的材质效果（Desktop 基准状态始终为 true）。
    bool overrideEnabled = false;

    /// 当前状态生效的材质与色调（当 overrideEnabled 为 false 时已继承 Desktop 的效果）。
    engine::dwm::WindowEffect effect{};

    [[nodiscard]] constexpr bool operator==(const StateSettings&) const noexcept = default;
};

/// 透明任务栏功能运行期使用的纯设置快照。
struct TransparencySettings
{
    bool enabled = contracts::settings::taskbar_transparency::kEnabled.defaultValue;
    contracts::settings::TaskbarShape shape = contracts::settings::taskbar_transparency::kShape.defaultValue;
    bool expandToFullOnMaximize = contracts::settings::taskbar_transparency::kExpandToFullOnMaximize.defaultValue;
    CapsuleMetrics capsule{};
    std::array<StateSettings, contracts::settings::kTaskbarStateCount> states{};
    bool hideBorder = contracts::settings::taskbar_transparency::kHideBorder.defaultValue;
    bool applyToSecondary = contracts::settings::taskbar_transparency::kApplyToSecondary.defaultValue;
    uint32_t transitionMs = contracts::settings::taskbar_transparency::kTransitionMs.defaultValue;

    /// 返回指定状态的配置条目；越界状态安全回退至 Desktop。
    [[nodiscard]] constexpr const StateSettings& State(contracts::settings::TaskbarState state) const noexcept
    {
        const auto index = static_cast<size_t>(state);
        if (index >= states.size())
        {
            return states[static_cast<size_t>(contracts::settings::TaskbarState::Desktop)];
        }
        return states[index];
    }

    /// 返回指定状态最终生效的窗口材质效果；Override 为 false 或越界时回退至 Desktop 效果。
    [[nodiscard]] constexpr engine::dwm::WindowEffect EffectFor(contracts::settings::TaskbarState state) const noexcept
    {
        const auto& entry = State(state);
        if (state == contracts::settings::TaskbarState::Desktop || entry.overrideEnabled)
        {
            return entry.effect;
        }
        return states[static_cast<size_t>(contracts::settings::TaskbarState::Desktop)].effect;
    }

    [[nodiscard]] constexpr bool operator==(const TransparencySettings&) const noexcept = default;
};

/// 从 ConfigStore 读取透明任务栏全部设置并完成 Override 继承解析。
/// 非法或缺失值由契约自动回退默认值，永不抛异常。
[[nodiscard]] TransparencySettings LoadSettings(const base::config::ConfigStore& config) noexcept;

} // namespace gp::features::taskbar_transparency
