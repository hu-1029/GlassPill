#include "settings_model.h"

namespace gp::features::taskbar_transparency
{

TransparencySettings LoadSettings(const base::config::ConfigStore& config) noexcept
{
    namespace tb = contracts::settings::taskbar_transparency;
    using contracts::settings::kTaskbarStateCount;
    using contracts::settings::TaskbarState;
    using engine::dwm::WindowEffect;

    TransparencySettings settings{};
    settings.enabled = config.Get(tb::kEnabled);
    settings.shape = config.Get(tb::kShape);
    settings.expandToFullOnMaximize = config.Get(tb::kExpandToFullOnMaximize);

    settings.capsule.cornerRadius = config.Get(tb::kCapsuleCornerRadius);
    settings.capsule.floatMargin = config.Get(tb::kCapsuleFloatMargin);
    settings.capsule.horizontalPadding = config.Get(tb::kCapsuleHorizontalPadding);
    settings.capsule.borderColor = config.Get(tb::kCapsuleBorderColor);

    // Desktop 是所有非覆盖状态的基准效果，始终使用自身配置并固定标记为启用覆盖。
    const WindowEffect desktopEffect{
        config.Get(tb::EffectSetting(TaskbarState::Desktop)),
        config.Get(tb::ColorSetting(TaskbarState::Desktop)),
    };

    constexpr auto kDesktopIndex = static_cast<size_t>(TaskbarState::Desktop);
    settings.states[kDesktopIndex] = StateSettings{
        .overrideEnabled = true,
        .effect = desktopEffect,
    };

    for (size_t index = 0U; index < kTaskbarStateCount; ++index)
    {
        if (index == kDesktopIndex)
        {
            continue;
        }

        const auto state = static_cast<TaskbarState>(index);
        const bool hasOverride = config.Get(tb::OverrideSetting(state));
        if (hasOverride)
        {
            const WindowEffect stateEffect{
                config.Get(tb::EffectSetting(state)),
                config.Get(tb::ColorSetting(state)),
            };
            settings.states[index] = StateSettings{
                .overrideEnabled = true,
                .effect = stateEffect,
            };
        }
        else
        {
            settings.states[index] = StateSettings{
                .overrideEnabled = false,
                .effect = desktopEffect,
            };
        }
    }

    settings.hideBorder = config.Get(tb::kHideBorder);
    settings.applyToSecondary = config.Get(tb::kApplyToSecondary);
    settings.transitionMs = config.Get(tb::kTransitionMs);
    return settings;
}

} // namespace gp::features::taskbar_transparency
