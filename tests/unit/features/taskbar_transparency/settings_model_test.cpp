#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/config/value.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/engine/dwm/effect.h>

#include "settings_model.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <utility>

namespace
{

namespace tb = gp::contracts::settings::taskbar_transparency;

using gp::base::config::Color;
using gp::base::config::ColorFromArgb;
using gp::base::config::ConfigStore;
using gp::base::config::ConfigValue;
using gp::base::config::CreateMemoryBackend;
using gp::contracts::settings::TaskbarEffect;
using gp::contracts::settings::TaskbarShape;
using gp::contracts::settings::TaskbarState;
using gp::engine::dwm::WindowEffect;
using gp::features::taskbar_transparency::LoadSettings;
using gp::features::taskbar_transparency::TransparencySettings;

TEST(TaskbarTransparencySettingsTest, ReloadsEveryOverrideCombinationWithoutLeakingOtherStates)
{
    ConfigStore store(CreateMemoryBackend());
    constexpr TaskbarState states[]{TaskbarState::Maximized, TaskbarState::StartOpen, TaskbarState::SearchOpen,
                                    TaskbarState::TaskViewOpen};
    constexpr TaskbarEffect effects[]{TaskbarEffect::Transparent, TaskbarEffect::SolidColor, TaskbarEffect::Acrylic,
                                      TaskbarEffect::Blur};
    for (const auto duration : {0U, 167U, 500U})
    {
        ASSERT_EQ(S_OK, store.Set(tb::kTransitionMs, duration));
        for (uint32_t offset = 0; offset < 4; ++offset)
        {
            const WindowEffect desktop{effects[offset], ColorFromArgb(0xB0123456U)};
            ASSERT_EQ(S_OK, store.Set(tb::kDesktopEffect, desktop.type));
            ASSERT_EQ(S_OK, store.Set(tb::kDesktopColor, desktop.color));
            for (uint32_t mask = 0; mask < 16; ++mask)
            {
                SCOPED_TRACE(mask);
                for (uint32_t i = 0; i < 4; ++i)
                {
                    ASSERT_EQ(S_OK, store.Set(tb::OverrideSetting(states[i]), (mask & (1U << i)) != 0));
                    ASSERT_EQ(S_OK, store.Set(tb::EffectSetting(states[i]), effects[(offset + i + 1) % 4]));
                    ASSERT_EQ(S_OK, store.Set(tb::ColorSetting(states[i]), ColorFromArgb(0x40765430U + i)));
                }
                const auto loaded = LoadSettings(store);
                EXPECT_EQ(loaded.transitionMs, duration);
                EXPECT_EQ(loaded.EffectFor(TaskbarState::Desktop), desktop);
                for (uint32_t i = 0; i < 4; ++i)
                {
                    const WindowEffect own{effects[(offset + i + 1) % 4], ColorFromArgb(0x40765430U + i)};
                    EXPECT_EQ(loaded.EffectFor(states[i]), (mask & (1U << i)) ? own : desktop);
                }
            }
        }
    }
}

TEST(TaskbarTransparencySettingsTest, EmptyStoreReturnsContractDefaultsAndInheritsDesktop)
{
    ConfigStore store(CreateMemoryBackend());
    const TransparencySettings settings = LoadSettings(store);

    EXPECT_TRUE(settings.enabled);
    EXPECT_EQ(settings.shape, TaskbarShape::FullWidth);
    EXPECT_TRUE(settings.expandToFullOnMaximize);

    EXPECT_EQ(settings.capsule.cornerRadius, 24U);
    EXPECT_EQ(settings.capsule.floatMargin, 4U);
    EXPECT_EQ(settings.capsule.horizontalPadding, 12U);
    EXPECT_EQ(settings.capsule.borderColor, ColorFromArgb(0x33FFFFFFU));

    const WindowEffect expectedDesktop{TaskbarEffect::Transparent, ColorFromArgb(0x00000000U)};
    const WindowEffect expectedMaximized{TaskbarEffect::SystemDefault, ColorFromArgb(0xCC202020U)};

    EXPECT_TRUE(settings.State(TaskbarState::Desktop).overrideEnabled);
    EXPECT_EQ(settings.State(TaskbarState::Desktop).effect, expectedDesktop);
    EXPECT_EQ(settings.EffectFor(TaskbarState::Desktop), expectedDesktop);

    EXPECT_TRUE(settings.State(TaskbarState::Maximized).overrideEnabled);
    EXPECT_EQ(settings.State(TaskbarState::Maximized).effect, expectedMaximized);
    EXPECT_EQ(settings.EffectFor(TaskbarState::Maximized), expectedMaximized);

    // 默认 Override 为 false 的状态全部继承 Desktop 效果。
    for (const TaskbarState state : {TaskbarState::StartOpen, TaskbarState::SearchOpen, TaskbarState::TaskViewOpen})
    {
        EXPECT_FALSE(settings.State(state).overrideEnabled);
        EXPECT_EQ(settings.State(state).effect, expectedDesktop);
        EXPECT_EQ(settings.EffectFor(state), expectedDesktop);
    }

    EXPECT_TRUE(settings.hideBorder);
    EXPECT_TRUE(settings.applyToSecondary);
    EXPECT_EQ(settings.transitionMs, 167U);
}

TEST(TaskbarTransparencySettingsTest, ExplicitMaximizedAcrylicKeepsUserTint)
{
    ConfigStore store(CreateMemoryBackend());
    const WindowEffect customized{TaskbarEffect::Acrylic, ColorFromArgb(0x80ABCDEFU)};
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kMaximizedEffect, customized.type)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kMaximizedColor, customized.color)));

    EXPECT_EQ(LoadSettings(store).EffectFor(TaskbarState::Maximized), customized);
}

TEST(TaskbarTransparencySettingsTest, ReadsShapeCapsuleMetricsAndCustomFlags)
{
    ConfigStore store(CreateMemoryBackend());
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kEnabled, false)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kShape, TaskbarShape::SegmentedCapsule)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kExpandToFullOnMaximize, false)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kCapsuleCornerRadius, 20U)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kCapsuleFloatMargin, 8U)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kCapsuleHorizontalPadding, 18U)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kCapsuleBorderColor, ColorFromArgb(0x55AABBCCU))));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kHideBorder, false)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kApplyToSecondary, false)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kTransitionMs, 250U)));

    const TransparencySettings settings = LoadSettings(store);
    EXPECT_FALSE(settings.enabled);
    EXPECT_EQ(settings.shape, TaskbarShape::SegmentedCapsule);
    EXPECT_FALSE(settings.expandToFullOnMaximize);
    EXPECT_EQ(settings.capsule.cornerRadius, 20U);
    EXPECT_EQ(settings.capsule.floatMargin, 8U);
    EXPECT_EQ(settings.capsule.horizontalPadding, 18U);
    EXPECT_EQ(settings.capsule.borderColor, ColorFromArgb(0x55AABBCCU));
    EXPECT_FALSE(settings.hideBorder);
    EXPECT_FALSE(settings.applyToSecondary);
    EXPECT_EQ(settings.transitionMs, 250U);
}

TEST(TaskbarTransparencySettingsTest, NonOverriddenStatesInheritDesktopAndOverriddenStatesUseOwnEffect)
{
    ConfigStore store(CreateMemoryBackend());

    const WindowEffect desktopEffect{TaskbarEffect::Blur, ColorFromArgb(0x80112233U)};
    const WindowEffect startEffect{TaskbarEffect::SolidColor, ColorFromArgb(0xFF445566U)};
    const WindowEffect taskViewEffect{TaskbarEffect::SystemDefault, ColorFromArgb(0x00000000U)};

    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kDesktopEffect, desktopEffect.type)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kDesktopColor, desktopEffect.color)));
    // 即使写入 Desktop.Override = false，Desktop 仍作为基准状态保留自身效果。
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kDesktopOverride, false)));

    // Maximized 关闭覆盖后应继承 Desktop，即使底层存有独立材质与颜色。
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kMaximizedOverride, false)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kMaximizedEffect, TaskbarEffect::SolidColor)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kMaximizedColor, ColorFromArgb(0xFF998877U))));

    // StartOpen 开启覆盖后使用自身效果。
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kStartOpenOverride, true)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kStartOpenEffect, startEffect.type)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kStartOpenColor, startEffect.color)));

    // SearchOpen 保持关闭覆盖，继承 Desktop。
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kSearchOpenOverride, false)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kSearchOpenEffect, TaskbarEffect::Acrylic)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kSearchOpenColor, ColorFromArgb(0xCCABCDEFU))));

    // TaskViewOpen 开启覆盖并使用 SystemDefault。
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kTaskViewOpenOverride, true)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kTaskViewOpenEffect, taskViewEffect.type)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kTaskViewOpenColor, taskViewEffect.color)));

    const TransparencySettings settings = LoadSettings(store);

    EXPECT_TRUE(settings.State(TaskbarState::Desktop).overrideEnabled);
    EXPECT_EQ(settings.State(TaskbarState::Desktop).effect, desktopEffect);

    EXPECT_FALSE(settings.State(TaskbarState::Maximized).overrideEnabled);
    EXPECT_EQ(settings.State(TaskbarState::Maximized).effect, desktopEffect);
    EXPECT_EQ(settings.EffectFor(TaskbarState::Maximized), desktopEffect);

    EXPECT_TRUE(settings.State(TaskbarState::StartOpen).overrideEnabled);
    EXPECT_EQ(settings.State(TaskbarState::StartOpen).effect, startEffect);
    EXPECT_EQ(settings.EffectFor(TaskbarState::StartOpen), startEffect);

    EXPECT_FALSE(settings.State(TaskbarState::SearchOpen).overrideEnabled);
    EXPECT_EQ(settings.State(TaskbarState::SearchOpen).effect, desktopEffect);
    EXPECT_EQ(settings.EffectFor(TaskbarState::SearchOpen), desktopEffect);

    EXPECT_TRUE(settings.State(TaskbarState::TaskViewOpen).overrideEnabled);
    EXPECT_EQ(settings.State(TaskbarState::TaskViewOpen).effect, taskViewEffect);
    EXPECT_EQ(settings.EffectFor(TaskbarState::TaskViewOpen), taskViewEffect);

    // 越界状态索引安全回退至 Desktop 效果。
    constexpr auto kOutOfRangeState = static_cast<TaskbarState>(99U);
    EXPECT_EQ(settings.EffectFor(kOutOfRangeState), desktopEffect);
}

TEST(TaskbarTransparencySettingsTest, InvalidAndOutOfRangeValuesFallbackOrClampSafely)
{
    auto backend = CreateMemoryBackend();
    auto* rawBackend = backend.get();
    ASSERT_NE(rawBackend, nullptr);
    ConfigStore store(std::move(backend));

    // 枚举越界值回退默认。
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kShape.key, ConfigValue{99U})));
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kDesktopEffect.key, ConfigValue{77U})));
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kMaximizedEffect.key, ConfigValue{88U})));

    // 数值越界值自动限幅。
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kCapsuleCornerRadius.key, ConfigValue{500U})));
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kCapsuleFloatMargin.key, ConfigValue{120U})));
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kCapsuleHorizontalPadding.key, ConfigValue{1U})));
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kTransitionMs.key, ConfigValue{5000U})));

    // 类型不匹配值回退默认。
    const ConfigValue invalidStr{std::wstring(L"bad")};
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kHideBorder.key, invalidStr)));
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kApplyToSecondary.key, invalidStr)));
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kExpandToFullOnMaximize.key, invalidStr)));
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kCapsuleBorderColor.key, invalidStr)));

    const TransparencySettings settings = LoadSettings(store);
    EXPECT_EQ(settings.shape, TaskbarShape::FullWidth);
    EXPECT_EQ(settings.State(TaskbarState::Desktop).effect.type, TaskbarEffect::Transparent);
    // StartOpen 默认不覆盖，应继承 Desktop 回退后的 Transparent。
    EXPECT_EQ(settings.State(TaskbarState::StartOpen).effect.type, TaskbarEffect::Transparent);
    // Maximized 默认开启覆盖，非法值应回退为系统材质。
    EXPECT_EQ(settings.State(TaskbarState::Maximized).effect.type, TaskbarEffect::SystemDefault);

    EXPECT_EQ(settings.capsule.cornerRadius, tb::kCapsuleCornerRadiusMax);
    EXPECT_EQ(settings.capsule.floatMargin, tb::kCapsuleFloatMarginMax);
    EXPECT_EQ(settings.capsule.horizontalPadding, tb::kCapsuleHorizontalPaddingMin);
    EXPECT_EQ(settings.capsule.borderColor, tb::kCapsuleBorderColor.defaultValue);
    EXPECT_EQ(settings.transitionMs, tb::kTransitionMsMax);
    EXPECT_TRUE(settings.hideBorder);
    EXPECT_TRUE(settings.applyToSecondary);
    EXPECT_TRUE(settings.expandToFullOnMaximize);

    // 后端为空指针时也应安全返回全部默认值。
    ConfigStore nullStore(nullptr);
    const TransparencySettings fallback = LoadSettings(nullStore);
    EXPECT_EQ(fallback.shape, TaskbarShape::FullWidth);
    EXPECT_EQ(fallback.transitionMs, 167U);
    EXPECT_EQ(fallback.State(TaskbarState::Desktop).effect.type, TaskbarEffect::Transparent);
}

} // namespace
