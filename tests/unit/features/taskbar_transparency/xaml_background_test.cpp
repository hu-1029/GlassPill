#include <gp/base/config/backend.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/xaml/xaml_host.h>

#include "accent_controller.h"
#include "xaml_background.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <semaphore>

namespace
{
namespace tb = gp::features::taskbar_transparency;
namespace xaml = gp::engine::xaml;
using gp::contracts::settings::TaskbarEffect;
using gp::contracts::settings::TaskbarShape;
using tb::detail::Appearance;
using tb::detail::BackdropActions;
using tb::detail::ElementActions;
using tb::detail::Part;
using xaml::PropertyId;

template <class T> T Value(const tb::detail::Actions& actions, PropertyId property)
{
    const auto it = std::ranges::find(actions, property, &xaml::PropertyAction::property);
    if (it == actions.end())
    {
        ADD_FAILURE() << "Missing property " << static_cast<int>(property);
        return {};
    }
    return std::get<T>(it->value);
}

TEST(XamlBackgroundTest, FullWidthRestoresGeometryAndLeavesSystemDefaultUntouched)
{
    Appearance style{TaskbarShape::FullWidth, {}, {}, {160}, true};
    for (const auto part : {Part::Fill, Part::Stroke, Part::Icons, Part::Tray})
    {
        EXPECT_TRUE(ElementActions(part, style, false).empty());
    }
    for (const auto effect :
         {TaskbarEffect::Transparent, TaskbarEffect::SolidColor, TaskbarEffect::Acrylic, TaskbarEffect::Blur})
    {
        style.effect.type = effect;
        EXPECT_EQ(Value<double>(ElementActions(Part::Fill, style, false), PropertyId::Opacity), 0);
        EXPECT_TRUE(ElementActions(Part::Icons, style, false).empty());
        EXPECT_TRUE(ElementActions(Part::Tray, style, false).empty());
        EXPECT_EQ(Value<double>(ElementActions(Part::Stroke, style, false), PropertyId::Opacity), 0);
        EXPECT_TRUE(BackdropActions({0, 0, 200, 48}, style, true, 96).empty());
    }
    style.hideBorder = false;
    EXPECT_TRUE(ElementActions(Part::Stroke, style, false).empty());
}

TEST(XamlBackgroundTest, CapsulesUseMeasuredWidthPaddingPhysicalStrokeAndHostBackdrop)
{
    using Color = gp::base::config::Color;
    Appearance style{TaskbarShape::CapsuleDock,
                     {TaskbarEffect::Transparent, {10, 20, 30, 128}},
                     {30, 6, 12, {42, 65, 87, 255}},
                     {160},
                     false};
    const RECT measured{70, 3, 230, 43};
    for (const auto shape : {TaskbarShape::CapsuleDock, TaskbarShape::SegmentedCapsule})
    {
        style.shape = shape;
        for (const auto part : {Part::Fill, Part::Stroke})
        {
            EXPECT_EQ(Value<double>(ElementActions(part, style, false), PropertyId::Opacity), 0);
        }
        EXPECT_EQ(Value<xaml::Thickness>(ElementActions(Part::Icons, style, false), PropertyId::Margin).bottom, 6);
        EXPECT_EQ(Value<double>(ElementActions(Part::Tray, style, false), PropertyId::Opacity),
                  shape == TaskbarShape::CapsuleDock ? 0 : 1);
        EXPECT_EQ(Value<double>(ElementActions(Part::Tray, style, true), PropertyId::Opacity), 1);
        style.effect.type = TaskbarEffect::Transparent;
        const auto actions = BackdropActions(measured, style, true, 144);
        EXPECT_EQ(Value<Color>(actions, PropertyId::Background), Color{});
        EXPECT_EQ(Value<Color>(actions, PropertyId::BorderBrush), style.metrics.borderColor);
        EXPECT_DOUBLE_EQ(Value<xaml::Thickness>(actions, PropertyId::BorderThickness).top, 2.0 / 3);
        EXPECT_EQ(Value<double>(actions, PropertyId::Width), 184);
        EXPECT_EQ(Value<double>(actions, PropertyId::Height), 40);
        EXPECT_EQ(Value<xaml::Thickness>(actions, PropertyId::Margin).left, 58);
        EXPECT_EQ(Value<xaml::CornerRadius>(actions, PropertyId::CornerRadius).bottomRight, 20);
        EXPECT_EQ(Value<double>(BackdropActions({70, 3, 270, 43}, style, true, 96), PropertyId::Width), 224);
        style.effect.type = TaskbarEffect::SolidColor;
        EXPECT_EQ(Value<Color>(BackdropActions(measured, style, true, 96), PropertyId::Background), style.effect.color);
        for (const auto material : {TaskbarEffect::Blur, TaskbarEffect::Acrylic})
        {
            style.effect.type = material;
            const auto glass = Value<xaml::HostBackdropAcrylicSpec>(BackdropActions(measured, style, true, 96),
                                                                    PropertyId::Background);
            EXPECT_EQ(glass.tint.r, 10);
            EXPECT_DOUBLE_EQ(glass.tintOpacity, 128.0 / 255.0);
            EXPECT_DOUBLE_EQ(glass.luminosityOpacity, material == TaskbarEffect::Blur ? 0.0 : 0.5);
        }
    }
    EXPECT_TRUE(BackdropActions({}, style, true, 96).empty());
    const auto physical = tb::detail::PhysicalBounds({10, 2, 110, 42}, {-1920, 1020}, 144);
    EXPECT_EQ(physical.left, -1905);
    EXPECT_EQ(physical.right, -1755);
    EXPECT_EQ(physical.top, 1023);
    EXPECT_EQ(physical.bottom, 1083);
}

TEST(XamlBackgroundTest, ExpansionReachesBothEdgesAndReleasesMarginsBeforeHandoff)
{
    Appearance style{TaskbarShape::FullWidth, {TaskbarEffect::Acrylic}, {22, 5, 12, {}}, {200}, true,
                     tb::Phase::Expand};
    const auto full = tb::detail::FullWidthBackdrop({0, 0, 1280, 48}, style, 144);
    EXPECT_DOUBLE_EQ(Value<double>(full, PropertyId::Width), 1280);
    EXPECT_DOUBLE_EQ(Value<double>(full, PropertyId::Height), 48);
    EXPECT_DOUBLE_EQ(Value<xaml::Thickness>(full, PropertyId::Margin).left, 0);
    EXPECT_DOUBLE_EQ(Value<xaml::CornerRadius>(full, PropertyId::CornerRadius).bottomLeft, 0);
    for (const auto part : {Part::Icons, Part::Tray})
    {
        EXPECT_DOUBLE_EQ(Value<xaml::Thickness>(ElementActions(part, style, false), PropertyId::Margin).bottom, 0);
    }
    EXPECT_DOUBLE_EQ(Value<double>(ElementActions(Part::Fill, style, false), PropertyId::Opacity), 0);
    style.effect = {};
    EXPECT_DOUBLE_EQ(Value<double>(ElementActions(Part::Fill, style, false), PropertyId::Opacity), 1);
    style.phase = tb::Phase::Restore;
    EXPECT_DOUBLE_EQ(Value<double>(ElementActions(Part::Fill, style, false), PropertyId::Opacity), 1);
}

TEST(XamlBackgroundTest, AncestorIslandTakesPriorityAndAmbiguousThreadsAreRejected)
{
    using tb::detail::Host;
    using tb::detail::ResolveHost;
    int ids[6]{};
    const std::array hosts{Host{reinterpret_cast<HWND>(&ids[0]), reinterpret_cast<HWND>(&ids[1]),
                                reinterpret_cast<HMONITOR>(&ids[2]), 10, true},
                           Host{reinterpret_cast<HWND>(&ids[3]), reinterpret_cast<HWND>(&ids[4]),
                                reinterpret_cast<HMONITOR>(&ids[5]), 10, false}};
    xaml::ElementMirror tree;
    xaml::ElementNode root{1, L"DesktopWindowXamlSource"};
    root.hostWindow = hosts[1].island;
    ASSERT_EQ(S_OK, tree.OnAdd(0, root));
    ASSERT_EQ(S_OK, tree.OnAdd(1, {2, L"Grid"}));
    ASSERT_EQ(S_OK, tree.OnAdd(2, {3, L"Rectangle", L"BackgroundFill", 0, {}, 10}));
    ASSERT_EQ(S_OK, tree.OnAdd(0, {4, L"Grid", L"Other", 0, {}, 10}));
    const auto owner = ResolveHost(tree, 3, hosts);
    ASSERT_NE(owner, nullptr);
    EXPECT_EQ(owner->monitor, hosts[1].monitor);
    EXPECT_EQ(ResolveHost(tree, 4, hosts), nullptr);
    EXPECT_EQ(ResolveHost(tree, 4, std::span(hosts).first(1)), &hosts[0]);
    EXPECT_EQ(ResolveHost(tree, 3, std::span(hosts).first(1)), nullptr);
    root.hostWindow = hosts[0].window;
    ASSERT_EQ(S_OK, tree.OnAdd(0, root));
    EXPECT_EQ(ResolveHost(tree, 3, hosts), &hosts[0]);
    ASSERT_EQ(S_OK, tree.OnRemove(1));
    EXPECT_EQ(ResolveHost(tree, 3, hosts), nullptr);
}

TEST(XamlBackgroundTest, EmptyExternalTreeReportsDegradedAndStopRemovesRules)
{
    using namespace gp::engine::runtime;
    using namespace std::chrono_literals;
    EngineThread thread;
    ASSERT_EQ(S_OK, thread.Start());
    ServiceRegistry services;
    auto host = std::make_shared<xaml::XamlHost>(thread);
    auto engine = std::make_shared<xaml::RuleEngine>(*host, 26100);
    services.Register(host);
    services.Register(engine);
    gp::base::config::ConfigStore config(gp::base::config::CreateMemoryBackend());
    gp::base::os::OsInfo os{};
    os.build = 26100;
    std::counting_semaphore<> degraded{0};
    FeatureContext context("taskbar_transparency", services, config, os, [&](FeatureStatus status, HRESULT hr) {
        if (status == FeatureStatus::Degraded && hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
        {
            degraded.release();
        }
    });
    tb::AccentController accent;
    tb::XamlBackground background(accent);
    EXPECT_EQ(S_OK, thread.InvokeSync(
                        [&] {
                            ASSERT_EQ(S_OK, host->AttachExternal());
                            ASSERT_EQ(S_OK, background.Start(context));
                            EXPECT_EQ(engine->Stats("taskbar_transparency.xaml").size(), 4U);
                        },
                        5000));
    EXPECT_TRUE(degraded.try_acquire_for(8s));
    EXPECT_EQ(S_OK, thread.InvokeSync(
                        [&] {
                            background.Stop();
                            background.Stop();
                            EXPECT_TRUE(engine->Stats("taskbar_transparency.xaml").empty());
                            EXPECT_TRUE(engine->Stats("taskbar_transparency.xaml.fallback").empty());
                            host->Detach();
                        },
                        5000));
    EXPECT_EQ(S_OK, thread.Stop(5000));
}
} // namespace
