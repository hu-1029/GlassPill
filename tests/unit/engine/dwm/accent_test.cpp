#include <gp/base/config/value.h>
#include <gp/base/core/scope.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/engine/dwm/accent.h>
#include <gp/engine/dwm/dwm_attributes.h>
#include <gp/engine/dwm/effect.h>

#include <gtest/gtest.h>

#include <cstdint>

namespace
{

using gp::base::config::Color;
using gp::contracts::settings::TaskbarEffect;
using gp::engine::dwm::AccentPolicy;
using gp::engine::dwm::AccentState;
using gp::engine::dwm::GetSetWindowCompositionAttribute;
using gp::engine::dwm::IsCloaked;
using gp::engine::dwm::kWcaAccentPolicy;
using gp::engine::dwm::SetAccentPolicy;
using gp::engine::dwm::SetBorderColor;
using gp::engine::dwm::SetCornerPreference;
using gp::engine::dwm::SetDarkMode;
using gp::engine::dwm::SetSystemBackdrop;
using gp::engine::dwm::ToAccentPolicy;
using gp::engine::dwm::WindowEffect;

static_assert(static_cast<int32_t>(AccentState::Disabled) == 0);
static_assert(static_cast<int32_t>(AccentState::Gradient) == 1);
static_assert(static_cast<int32_t>(AccentState::TransparentGradient) == 2);
static_assert(static_cast<int32_t>(AccentState::BlurBehind) == 3);
static_assert(static_cast<int32_t>(AccentState::AcrylicBlurBehind) == 4);
static_assert(static_cast<int32_t>(AccentState::HostBackdrop) == 5);
static_assert(static_cast<int32_t>(AccentState::InvalidState) == 6);

TEST(DwmAccentTest, ResolvesAndCachesSetWindowCompositionAttribute)
{
    const auto first = GetSetWindowCompositionAttribute();
    const auto second = GetSetWindowCompositionAttribute();

    EXPECT_NE(nullptr, first);
    EXPECT_EQ(first, second);
    EXPECT_EQ(19U, kWcaAccentPolicy);
}

TEST(DwmAccentTest, RejectsNullWindowHandle)
{
    EXPECT_EQ(E_INVALIDARG, SetAccentPolicy(nullptr, AccentPolicy{}));
    EXPECT_EQ(E_INVALIDARG, SetSystemBackdrop(nullptr, DWMSBT_AUTO));
    EXPECT_EQ(E_INVALIDARG, SetBorderColor(nullptr, DWMWA_COLOR_NONE));
    EXPECT_EQ(E_INVALIDARG, SetCornerPreference(nullptr, DWMWCP_ROUND));
    EXPECT_EQ(E_INVALIDARG, SetDarkMode(nullptr, true));
    EXPECT_FALSE(IsCloaked(nullptr));
}

TEST(DwmAccentTest, AppliesAccentPolicyToNormalWindow)
{
    const HWND hwnd = ::CreateWindowExW(0U, L"STATIC", L"GlassPillDwmAccentTest", WS_OVERLAPPEDWINDOW, 0, 0, 120, 80,
                                        nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    ASSERT_NE(nullptr, hwnd);
    const auto destroyGuard = gp::base::core::MakeScopeExit([hwnd]() noexcept { ::DestroyWindow(hwnd); });

    EXPECT_FALSE(IsCloaked(hwnd));

    const WindowEffect effects[] = {
        WindowEffect{TaskbarEffect::Transparent, Color{0x00U, 0x00U, 0x00U, 0x00U}},
        WindowEffect{TaskbarEffect::SolidColor, Color{0x20U, 0x30U, 0x40U, 0xFFU}},
        WindowEffect{TaskbarEffect::Acrylic, Color{0x20U, 0x20U, 0x20U, 0x00U}},
        WindowEffect{TaskbarEffect::Blur, Color{0x10U, 0x10U, 0x10U, 0x80U}},
        WindowEffect{TaskbarEffect::SystemDefault, Color{0x00U, 0x00U, 0x00U, 0x00U}},
    };

    for (const WindowEffect& effect : effects)
    {
        EXPECT_EQ(S_OK, SetAccentPolicy(hwnd, ToAccentPolicy(effect)));
    }
}

} // namespace
