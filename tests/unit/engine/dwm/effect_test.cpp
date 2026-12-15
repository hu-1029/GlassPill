#include <gp/base/config/value.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/engine/dwm/accent.h>
#include <gp/engine/dwm/color.h>
#include <gp/engine/dwm/effect.h>

#include <gtest/gtest.h>

namespace
{

using gp::base::config::Color;
using gp::contracts::settings::TaskbarEffect;
using gp::engine::dwm::AccentPolicy;
using gp::engine::dwm::AccentState;
using gp::engine::dwm::kAccentFlagUseGradientColor;
using gp::engine::dwm::RgbaToAbgr;
using gp::engine::dwm::ToAccentPolicy;
using gp::engine::dwm::WindowEffect;

TEST(DwmEffectTest, MapsTransparentToTransparentGradientWithClearColor)
{
    // 即使调用方传入了非透明色调，Transparent 仍强制映射为全透明色 0x00000000。
    const WindowEffect effect{TaskbarEffect::Transparent, Color{0x11U, 0x22U, 0x33U, 0xCCU}};
    const AccentPolicy policy = ToAccentPolicy(effect);

    EXPECT_EQ(AccentState::TransparentGradient, policy.state);
    EXPECT_EQ(kAccentFlagUseGradientColor, policy.flags);
    EXPECT_EQ(0x00000000U, policy.gradientColor);
    EXPECT_EQ(0U, policy.animationId);
}

TEST(DwmEffectTest, MapsSolidColorToGradient)
{
    const Color color{0x10U, 0x20U, 0x30U, 0xFFU};
    const AccentPolicy policy = ToAccentPolicy(WindowEffect{TaskbarEffect::SolidColor, color});

    EXPECT_EQ(AccentState::Gradient, policy.state);
    EXPECT_EQ(kAccentFlagUseGradientColor, policy.flags);
    EXPECT_EQ(RgbaToAbgr(color), policy.gradientColor);
    EXPECT_EQ(0U, policy.animationId);
}

TEST(DwmEffectTest, MapsAcrylicToAcrylicBlurBehindAndNormalizesZeroAlpha)
{
    const Color translucent{0x20U, 0x30U, 0x40U, 0xCCU};
    const AccentPolicy translucentPolicy = ToAccentPolicy(WindowEffect{TaskbarEffect::Acrylic, translucent});
    EXPECT_EQ(AccentState::AcrylicBlurBehind, translucentPolicy.state);
    EXPECT_EQ(kAccentFlagUseGradientColor, translucentPolicy.flags);
    EXPECT_EQ(RgbaToAbgr(translucent), translucentPolicy.gradientColor);
    EXPECT_EQ(0U, translucentPolicy.animationId);

    // alpha 为 0 时自动提升至 1，避免 DWM 亚克力退化为不透明。
    const Color zeroAlpha{0x20U, 0x30U, 0x40U, 0x00U};
    const AccentPolicy zeroAlphaPolicy = ToAccentPolicy(WindowEffect{TaskbarEffect::Acrylic, zeroAlpha});
    EXPECT_EQ(AccentState::AcrylicBlurBehind, zeroAlphaPolicy.state);
    EXPECT_EQ(kAccentFlagUseGradientColor, zeroAlphaPolicy.flags);
    EXPECT_EQ(RgbaToAbgr(Color{0x20U, 0x30U, 0x40U, 0x01U}), zeroAlphaPolicy.gradientColor);
    EXPECT_EQ(0U, zeroAlphaPolicy.animationId);
}

TEST(DwmEffectTest, MapsBlurToBlurBehind)
{
    const Color tint{0x44U, 0x55U, 0x66U, 0x80U};
    const AccentPolicy policy = ToAccentPolicy(WindowEffect{TaskbarEffect::Blur, tint});

    EXPECT_EQ(AccentState::BlurBehind, policy.state);
    EXPECT_EQ(0U, policy.flags);
    EXPECT_EQ(RgbaToAbgr(tint), policy.gradientColor);
    EXPECT_EQ(0U, policy.animationId);
}

TEST(DwmEffectTest, MapsSystemDefaultAndUnknownEffectToDisabled)
{
    const AccentPolicy defaultPolicy =
        ToAccentPolicy(WindowEffect{TaskbarEffect::SystemDefault, Color{0xFFU, 0xFFU, 0xFFU, 0xFFU}});
    EXPECT_EQ(AccentState::Disabled, defaultPolicy.state);
    EXPECT_EQ(0U, defaultPolicy.flags);
    EXPECT_EQ(0U, defaultPolicy.gradientColor);
    EXPECT_EQ(0U, defaultPolicy.animationId);

    const auto invalidType = static_cast<TaskbarEffect>(99U);
    const AccentPolicy fallbackPolicy = ToAccentPolicy(WindowEffect{invalidType, Color{0xFFU, 0xFFU, 0xFFU, 0xFFU}});
    EXPECT_EQ(AccentState::Disabled, fallbackPolicy.state);
    EXPECT_EQ(0U, fallbackPolicy.flags);
    EXPECT_EQ(0U, fallbackPolicy.gradientColor);
    EXPECT_EQ(0U, fallbackPolicy.animationId);
}

} // namespace
