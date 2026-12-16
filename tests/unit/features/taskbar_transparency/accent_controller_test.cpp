#include <gp/base/config/backend.h>
#include <gp/engine/dwm/dwm_attributes.h>
#include <gp/engine/hook/hook_registry.h>
#include <gp/engine/shell/taskbar_locator.h>

#include "accent_controller.h"

#include <gtest/gtest.h>

#include <array>
#include <memory>

namespace
{
namespace dwm = gp::engine::dwm;
namespace shell = gp::engine::shell;
namespace transparency = gp::features::taskbar_transparency;
using gp::contracts::settings::TaskbarEffect;
using gp::contracts::settings::TaskbarShape;
using gp::engine::hook::HookRegistry;
using transparency::AccentController;
using Window = wil::unique_any<HWND, decltype(&::DestroyWindow), ::DestroyWindow>;
using Region = wil::unique_any<HRGN, decltype(&::DeleteObject), ::DeleteObject>;

constexpr char kGroup[] = "taskbar_transparency.dwm";
constexpr dwm::WindowEffect kSolid{TaskbarEffect::SolidColor, {20, 40, 60, 80}};

class AccentControllerTest : public testing::Test
{
  protected:
    void SetUp() override
    {
        m_services.Register(m_registry);
        m_previous = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        WNDCLASSW wc{};
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpfnWndProc = ::DefWindowProcW;
        wc.lpszClassName = shell::kPrimaryTaskbarClass.data();
        ASSERT_NE(::RegisterClassW(&wc), 0);
        wc.lpszClassName = shell::kSecondaryTaskbarClass.data();
        ASSERT_NE(::RegisterClassW(&wc), 0);
        m_taskbar = Create(shell::kPrimaryTaskbarClass.data());
        m_other = Create(L"STATIC");
        ASSERT_TRUE(m_taskbar);
        ASSERT_TRUE(m_other);
        ASSERT_EQ(m_controller.Start(m_context), S_OK);
        ASSERT_TRUE(m_registry->IsInstalled(kGroup));
    }

    void TearDown() override
    {
        m_controller.Stop();
        m_taskbar.reset();
        m_other.reset();
        ::UnregisterClassW(shell::kPrimaryTaskbarClass.data(), ::GetModuleHandleW(nullptr));
        ::UnregisterClassW(shell::kSecondaryTaskbarClass.data(), ::GetModuleHandleW(nullptr));
        if (m_previous)
        {
            ::SetThreadDpiAwarenessContext(m_previous);
        }
    }

    static Window Create(LPCWSTR name)
    {
        return Window(::CreateWindowExW(0, name, L"", WS_POPUP, 100, 200, 600, 80, nullptr, nullptr,
                                        ::GetModuleHandleW(nullptr), nullptr));
    }

    static void CheckRewrite(HWND hwnd, const dwm::AccentPolicy& expected)
    {
        const auto set = dwm::GetSetWindowCompositionAttribute();
        ASSERT_NE(set, nullptr);
        dwm::AccentPolicy reset{};
        dwm::WINDOWCOMPOSITIONATTRIBDATA data{dwm::kWcaAccentPolicy, &reset, sizeof(reset)};
        const auto before = AccentController::Stats();
        EXPECT_TRUE(set(hwnd, &data));
        const auto after = AccentController::Stats();
        EXPECT_EQ(after.accentCalls, before.accentCalls + 1);
        EXPECT_EQ(after.lastAccent, expected);
        EXPECT_EQ(data.pvData, &reset);
        EXPECT_EQ(reset, dwm::AccentPolicy{});
    }

    static void CheckAttribute(HWND hwnd, DWORD attribute, DWORD requested, DWORD expected)
    {
        const auto before = AccentController::Stats();
        (void)::DwmSetWindowAttribute(hwnd, attribute, &requested, sizeof(requested));
        const auto after = AccentController::Stats();
        EXPECT_EQ(after.backdropCalls, before.backdropCalls + 1);
        EXPECT_EQ(after.lastAttribute, attribute);
        EXPECT_EQ(after.lastValue, expected);
    }

    gp::engine::runtime::ServiceRegistry m_services;
    std::shared_ptr<HookRegistry> m_registry = std::make_shared<HookRegistry>();
    gp::base::config::ConfigStore m_config{gp::base::config::CreateMemoryBackend()};
    gp::base::os::OsInfo m_os{};
    gp::engine::runtime::FeatureContext m_context{"taskbar_transparency", m_services, m_config, m_os};
    DPI_AWARENESS_CONTEXT m_previous = nullptr;
    Window m_taskbar;
    Window m_other;
    AccentController m_controller;
};

TEST_F(AccentControllerTest, OnlyManagedWindowsAndSelectedAttributesAreRewrittenUntilStop)
{
    const auto hwnd = m_taskbar.get();
    CheckRewrite(hwnd, dwm::ToAccentPolicy({TaskbarEffect::Transparent, {}}));
    for (const auto type :
         {TaskbarEffect::SolidColor, TaskbarEffect::Acrylic, TaskbarEffect::Blur, TaskbarEffect::Transparent})
    {
        const dwm::WindowEffect effect{type, {1, 2, 3, 0}};
        ASSERT_TRUE(SUCCEEDED(m_controller.Apply(hwnd, TaskbarShape::FullWidth, effect, {})));
        CheckRewrite(hwnd, dwm::ToAccentPolicy(effect));
    }
    CheckAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, DWMSBT_MAINWINDOW, DWMSBT_NONE);
    CheckAttribute(hwnd, DWMWA_USE_HOSTBACKDROPBRUSH, TRUE, FALSE);

    const auto before = AccentController::Stats();
    EXPECT_EQ(m_controller.Apply(m_other.get(), TaskbarShape::FullWidth, kSolid, {}), S_FALSE);
    (void)dwm::SetAccentPolicy(m_other.get(), {});
    (void)dwm::SetSystemBackdrop(m_other.get(), DWMSBT_AUTO);
    (void)dwm::SetDarkMode(hwnd, true);
    dwm::WINDOWCOMPOSITIONATTRIBDATA unrelated{};
    (void)dwm::GetSetWindowCompositionAttribute()(hwnd, &unrelated);
    EXPECT_EQ(AccentController::Stats().accentCalls, before.accentCalls);
    EXPECT_EQ(AccentController::Stats().backdropCalls, before.backdropCalls);

    m_controller.Stop();
    EXPECT_FALSE(m_registry->IsInstalled(kGroup));
    (void)dwm::SetAccentPolicy(hwnd, {});
    (void)dwm::SetSystemBackdrop(hwnd, DWMSBT_AUTO);
    EXPECT_EQ(AccentController::Stats().accentCalls, before.accentCalls);
    EXPECT_EQ(AccentController::Stats().backdropCalls, before.backdropCalls);
}

TEST_F(AccentControllerTest, PhysicalCapsulesLeaveSidesCornersAndGapOutsideTheWindow)
{
    const auto hwnd = m_taskbar.get();
    RECT bounds{};
    ASSERT_TRUE(::GetWindowRect(hwnd, &bounds));
    std::array<RECT, 2> rects{RECT{100, 10, 300, 70}, RECT{400, 10, 550, 70}};
    for (auto& rect : rects)
    {
        ::OffsetRect(&rect, bounds.left, bounds.top);
    }
    Region region(::CreateRectRgn(0, 0, 0, 0));
    ASSERT_TRUE(region);
    ASSERT_TRUE(SUCCEEDED(m_controller.Apply(hwnd, TaskbarShape::SegmentedCapsule, kSolid, rects)));
    CheckRewrite(hwnd, dwm::ToAccentPolicy({TaskbarEffect::Transparent, {}}));
    CheckAttribute(hwnd, DWMWA_USE_HOSTBACKDROPBRUSH, FALSE, TRUE);
    CheckAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, DWMSBT_MAINWINDOW, DWMSBT_NONE);
    ASSERT_EQ(::GetWindowRgn(hwnd, region.get()), COMPLEXREGION);
    EXPECT_TRUE(::PtInRegion(region.get(), 150, 40));
    EXPECT_TRUE(::PtInRegion(region.get(), 450, 40));
    EXPECT_FALSE(::PtInRegion(region.get(), 50, 40));
    EXPECT_FALSE(::PtInRegion(region.get(), 100, 10));
    EXPECT_FALSE(::PtInRegion(region.get(), 350, 40));
    EXPECT_FALSE(::PtInRegion(region.get(), 580, 40));

    const auto single = std::span<const RECT>(rects).first(1);
    ASSERT_TRUE(SUCCEEDED(m_controller.Apply(hwnd, TaskbarShape::CapsuleDock, kSolid, single)));
    ASSERT_NE(::GetWindowRgn(hwnd, region.get()), ERROR);
    EXPECT_TRUE(::PtInRegion(region.get(), 150, 40));
    EXPECT_FALSE(::PtInRegion(region.get(), 450, 40));
    // XAML 动画帧只更新裁剪，不再写入 DWM 策略。
    const auto beforeFrame = AccentController::Stats();
    rects[0].right += 80;
    ASSERT_EQ(m_controller.UpdateRegion(hwnd, single, 20), S_OK);
    ASSERT_NE(::GetWindowRgn(hwnd, region.get()), ERROR);
    EXPECT_TRUE(::PtInRegion(region.get(), 350, 40));
    EXPECT_EQ(AccentController::Stats().accentCalls, beforeFrame.accentCalls);
    EXPECT_EQ(AccentController::Stats().backdropCalls, beforeFrame.backdropCalls);
    ASSERT_TRUE(SUCCEEDED(m_controller.Apply(hwnd, TaskbarShape::FullWidth, kSolid, rects)));
    EXPECT_EQ(m_controller.UpdateRegion(hwnd, single, 20), S_FALSE);
    EXPECT_EQ(::GetWindowRgn(hwnd, region.get()), ERROR);
    CheckRewrite(hwnd, dwm::ToAccentPolicy(kSolid));
    ASSERT_TRUE(SUCCEEDED(m_controller.Apply(hwnd, TaskbarShape::CapsuleDock, kSolid, single)));
    m_controller.Stop();
    EXPECT_EQ(::GetWindowRgn(hwnd, region.get()), ERROR);
}

TEST_F(AccentControllerTest, TracksLateSecondaryAndForgetsDestroyedHandles)
{
    auto secondary = Create(shell::kSecondaryTaskbarClass.data());
    ASSERT_TRUE(secondary);
    const auto hwnd = secondary.get();
    const auto waitForTracking = [hwnd](bool expected) {
        const auto start = ::GetTickCount64();
        do
        {
            MSG message{};
            while (::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                ::TranslateMessage(&message);
                ::DispatchMessageW(&message);
            }
            const auto before = AccentController::Stats().accentCalls;
            (void)dwm::SetAccentPolicy(hwnd, {});
            if ((AccentController::Stats().accentCalls != before) == expected)
            {
                return true;
            }
            (void)::MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
        } while (::GetTickCount64() - start < 3000);
        return false;
    };
    ::NotifyWinEvent(EVENT_OBJECT_CREATE, hwnd, OBJID_WINDOW, CHILDID_SELF);
    ASSERT_TRUE(waitForTracking(true));
    CheckRewrite(hwnd, dwm::ToAccentPolicy({TaskbarEffect::Transparent, {}}));

    auto settings = transparency::LoadSettings(m_config);
    settings.applyToSecondary = false;
    m_controller.OnSettingsChanged(settings);
    const auto disabled = AccentController::Stats().accentCalls;
    (void)dwm::SetAccentPolicy(hwnd, {});
    EXPECT_EQ(AccentController::Stats().accentCalls, disabled);
    settings.applyToSecondary = true;
    m_controller.OnSettingsChanged(settings);
    CheckRewrite(hwnd, dwm::ToAccentPolicy({TaskbarEffect::Transparent, {}}));
    secondary.reset();
    EXPECT_TRUE(waitForTracking(false));
}
} // namespace
