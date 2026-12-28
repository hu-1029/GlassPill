#include <gp/base/config/backend.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/xaml/xaml_host.h>

#include "accent_controller.h"
#include "early_tree_test.h"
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
        const auto embedded = ElementActions(Part::Tray, style, false, true);
        ASSERT_EQ(1U, embedded.size());
        EXPECT_EQ(Value<double>(embedded, PropertyId::Opacity), shape == TaskbarShape::CapsuleDock ? 0 : 1);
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

TEST(XamlBackgroundTest, EarlyAddHidesInlineAndRestoresOriginalOnSettingsChangeAndStop)
{
    using namespace gp::engine::runtime;
    EngineThread thread;
    ASSERT_EQ(S_OK, thread.Start());
    const auto run = [&] {
        gp::base::os::OsInfo os{};
        os.build = 26100;
        auto tree = std::make_shared<xaml::detail::EarlyTreeTest>(thread, os.build);
        ASSERT_EQ(S_OK, tree->host->AttachExternal());
        ServiceRegistry services;
        services.Register(tree->host);
        services.Register(std::shared_ptr<xaml::RuleEngine>(tree, &tree->engine));
        gp::base::config::ConfigStore config(gp::base::config::CreateMemoryBackend());
        FeatureContext context("taskbar_transparency", services, config, os);
        tb::AccentController accent;
        static int display;
        const auto monitor = reinterpret_cast<HMONITOR>(&display);
        tb::XamlBackground background(accent, [] {
            return std::vector<tb::detail::Host>{
                {nullptr, nullptr, reinterpret_cast<HMONITOR>(&display), ::GetCurrentThreadId(), false}};
        });
        auto settings = tb::LoadSettings(config);
        // 配置在两层启动之间变更时，首帧仍使用同一份快照，直到收到设置更新。
        ASSERT_TRUE(settings.hideBorder);
        ASSERT_TRUE(SUCCEEDED(config.Set(gp::contracts::settings::taskbar_transparency::kHideBorder, false)));
        ASSERT_EQ(S_OK, background.Start(context, settings));
        auto& writer = tree->writer;
        const xaml::test::Key fill{3, PropertyId::Opacity};
        const xaml::test::Key stroke{4, PropertyId::Opacity};
        const auto original = std::make_shared<xaml::PropertyValue>(0.63);
        writer.values[fill] = original;
        writer.defer = true;
        ASSERT_EQ(S_OK, tree->Add(1, L"Taskbar.TaskbarBackground"));
        ASSERT_EQ(S_OK, tree->Add(2, L"Grid", 1));
        ASSERT_EQ(S_OK, tree->Add(3, L"Rectangle", 2, L"BackgroundFill"));
        // STA 尚未返回消息循环，普通属性写入只会入队，主备双命中也只能写一次。
        EXPECT_TRUE(writer.queue.empty());
        EXPECT_EQ(1, writer.writes);
        EXPECT_DOUBLE_EQ(0.0, writer.Number(3, PropertyId::Opacity));
        ASSERT_EQ(S_OK, tree->Add(4, L"Rectangle", 2, L"BackgroundStroke"));
        EXPECT_DOUBLE_EQ(0.0, writer.Number(4, PropertyId::Opacity));
        ASSERT_EQ(S_OK, tree->Add(5, L"Rectangle", 0, L"BackgroundFill"));
        EXPECT_EQ(2, writer.writes);
        writer.defer = false;

        const auto transparent = settings.EffectFor(gp::contracts::settings::TaskbarState::Desktop);
        ASSERT_EQ(S_OK, background.SetAppearance(monitor, TaskbarShape::FullWidth, transparent, {}, {}));
        settings = tb::LoadSettings(config);
        ASSERT_FALSE(settings.hideBorder);
        background.OnSettingsChanged(settings);
        EXPECT_FALSE(writer.values.contains(stroke));
        EXPECT_EQ(1U, writer.reads[fill]);
        ASSERT_EQ(S_OK, tree->Add(6, L"Rectangle", 2, L"BackgroundStroke"));
        EXPECT_FALSE(writer.values.contains({6, PropertyId::Opacity}));

        auto& desktop = settings.states[static_cast<size_t>(gp::contracts::settings::TaskbarState::Desktop)].effect;
        desktop.type = TaskbarEffect::SystemDefault;
        background.OnSettingsChanged(settings);
        ASSERT_EQ(S_OK,
                  background.SetAppearance(monitor, TaskbarShape::FullWidth, {}, {}, {160}, tb::Phase::Restore, [] {}));
        EXPECT_DOUBLE_EQ(1.0, writer.Number(3, PropertyId::Opacity));
        ASSERT_EQ(S_OK, background.SetAppearance(monitor, TaskbarShape::FullWidth, {}, {}, {}));
        EXPECT_EQ(original, writer.values.at(fill));
        EXPECT_EQ(1U, writer.reads[fill]);
        ASSERT_EQ(S_OK, tree->Add(7, L"Rectangle", 2, L"BackgroundFill"));
        EXPECT_FALSE(writer.values.contains({7, PropertyId::Opacity}));

        desktop = transparent;
        background.OnSettingsChanged(settings);
        ASSERT_EQ(S_OK, background.SetAppearance(monitor, TaskbarShape::FullWidth, transparent, {}, {}));
        EXPECT_DOUBLE_EQ(0.0, writer.Number(3, PropertyId::Opacity));
        ASSERT_EQ(S_OK, background.SetAppearance(monitor, TaskbarShape::FullWidth, {}, {}, {}, tb::Phase::Restore));
        EXPECT_EQ(original, writer.values.at(fill));
        ASSERT_EQ(S_OK, background.SetAppearance(monitor, TaskbarShape::FullWidth, transparent, {}, {}));
        ASSERT_EQ(S_OK, tree->Add(10, L"Rectangle", 2, L"BackgroundFill"));
        EXPECT_DOUBLE_EQ(0.0, writer.Number(10, PropertyId::Opacity));
        settings.applyToSecondary = false;
        background.OnSettingsChanged(settings);
        EXPECT_EQ(original, writer.values.at(fill));
        EXPECT_FALSE(writer.values.contains({10, PropertyId::Opacity}));
        ASSERT_EQ(S_OK, tree->Add(8, L"Rectangle", 2, L"BackgroundFill"));
        EXPECT_FALSE(writer.values.contains({8, PropertyId::Opacity}));

        settings.applyToSecondary = true;
        background.OnSettingsChanged(settings);
        EXPECT_DOUBLE_EQ(0.0, writer.Number(3, PropertyId::Opacity));
        ASSERT_EQ(S_OK, tree->Add(9, L"Rectangle", 2, L"BackgroundFill"));
        EXPECT_DOUBLE_EQ(0.0, writer.Number(9, PropertyId::Opacity));
        // 图标同时匹配主备选择器。仅胶囊配置需要观察，临时展开时仍要保留同一令牌。
        ASSERT_EQ(S_OK, tree->Add(20, L"Taskbar.TaskbarFrame"));
        ASSERT_EQ(S_OK, tree->Add(21, L"Grid", 20, L"RootGrid"));
        ASSERT_EQ(S_OK, tree->Add(22, L"Taskbar.TaskbarCollapsibleView", 21));
        background.OnSettingsChanged(settings);
        EXPECT_FALSE(writer.watches.contains(22));
        settings.shape = TaskbarShape::CapsuleDock;
        background.OnSettingsChanged(settings);
        const auto watch = writer.watches[22];
        ASSERT_FALSE(watch.expired());
        ASSERT_EQ(S_OK, background.SetAppearance(monitor, TaskbarShape::FullWidth, transparent, {}, {}));
        EXPECT_FALSE(watch.expired());
        settings.shape = TaskbarShape::FullWidth;
        background.OnSettingsChanged(settings);
        EXPECT_TRUE(watch.expired());
        background.Stop();
        EXPECT_EQ(original, writer.values.at(fill));
        EXPECT_FALSE(writer.values.contains({9, PropertyId::Opacity}));
    };
    EXPECT_EQ(S_OK, thread.InvokeSync(run, 5000));
    EXPECT_EQ(S_OK, thread.Stop(5000));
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
                            ASSERT_EQ(S_OK, background.Start(context, tb::LoadSettings(config)));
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

void CheckLateTray(bool failBackdrop)
{
    using namespace gp::engine::runtime;
    using namespace std::chrono_literals;
    EngineThread thread;
    ASSERT_EQ(S_OK, thread.Start());
    ServiceRegistry services;
    auto tree = std::make_shared<xaml::detail::EarlyTreeTest>(thread, 26300);
    services.Register(tree->host);
    services.Register(std::shared_ptr<xaml::RuleEngine>(tree, &tree->engine));
    gp::base::config::ConfigStore config(gp::base::config::CreateMemoryBackend());
    gp::base::os::OsInfo os{};
    os.build = 26300;
    std::counting_semaphore<> degraded{0};
    std::counting_semaphore<> resolved{0};
    unsigned running = 0;
    HRESULT lastError = S_OK;
    FeatureContext context("taskbar_transparency", services, config, os, [&](FeatureStatus status, HRESULT hr) {
        lastError = hr;
        if (status == FeatureStatus::Degraded && hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
        {
            degraded.release();
        }
        else
        {
            running += status == FeatureStatus::Running ? 1U : 0U;
            resolved.release();
        }
    });
    tb::AccentController accent;
    tb::XamlBackground background(accent, [] {
        return std::vector<tb::detail::Host>{{nullptr, nullptr, nullptr, ::GetCurrentThreadId(), true}};
    });
    auto settings = tb::LoadSettings(config);
    settings.shape = TaskbarShape::FullWidth;
    EXPECT_EQ(S_OK, thread.InvokeSync(
                        [&] {
                            ASSERT_EQ(S_OK, tree->host->AttachExternal());
                            ASSERT_EQ(S_OK, background.Start(context, settings));
                            EXPECT_EQ(tree->engine.Stats("taskbar_transparency.xaml").size(), 5U);
                            EXPECT_EQ(tree->engine.Stats("taskbar_transparency.xaml.fallback").size(), 1U);
                        },
                        5000));
    EXPECT_TRUE(degraded.try_acquire_for(8s));
    const auto load = [&] {
        ASSERT_EQ(S_OK, tree->Add(1, L"Windows.UI.Xaml.Hosting.DesktopWindowXamlSource"));
        ASSERT_EQ(S_OK, tree->Add(2, L"Windows.UI.Xaml.Internal.RootScrollViewer", 1));
        ASSERT_EQ(S_OK, tree->Add(3, L"ScrollContentPresenter", 2));
        ASSERT_EQ(S_OK, tree->Add(4, L"Border", 3));
        ASSERT_EQ(S_OK, tree->Add(5, L"Taskbar.TaskbarFrame", 4, L"TaskbarFrame"));
        ASSERT_EQ(S_OK, tree->Add(6, L"Grid", 5, L"RootGrid"));
        ASSERT_EQ(S_OK, tree->Add(7, L"Microsoft.UI.Xaml.Controls.ItemsRepeater", 6, L"TaskbarFrameRepeater"));
        ASSERT_EQ(S_OK, tree->Add(8, L"Taskbar.TaskbarExtensionElement", 7));
        ASSERT_EQ(S_OK, tree->Add(10, L"SystemTray.SystemTrayFrame", 9));
        ASSERT_EQ(S_OK, tree->Add(11, L"Taskbar.TaskbarBackground", 6, L"BackgroundControl"));
        ASSERT_EQ(S_OK, tree->Add(12, L"Grid", 11));
        ASSERT_EQ(S_OK, tree->Add(13, L"Rectangle", 12, L"BackgroundFill"));
        ASSERT_EQ(S_OK, tree->Add(14, L"Rectangle", 12, L"BackgroundStroke"));
        ASSERT_EQ(S_OK, tree->Add(15, L"Rectangle", 6, L"ScreenEdgeStroke"));
        if (failBackdrop)
        {
            // 测试节点没有真实 UI 上下文，要求创建衬底会使 Bind 返回 E_INVALIDARG。
            settings.shape = TaskbarShape::CapsuleDock;
        }
        background.OnSettingsChanged(settings);
        EXPECT_EQ(0U, running);
        EXPECT_EQ(failBackdrop ? E_INVALIDARG : HRESULT_FROM_WIN32(ERROR_NOT_FOUND), lastError);
        // 最后一个父节点到达，依赖真实订阅回调刷新并恢复状态。
        ASSERT_EQ(S_OK, tree->Add(9, L"ContentPresenter", 8));
    };
    EXPECT_EQ(S_OK, thread.InvokeSync(load, 5000));
    EXPECT_TRUE(resolved.try_acquire_for(2s));
    EXPECT_EQ(S_OK, thread.InvokeSync(
                        [&] {
                            background.OnSettingsChanged(settings);
                            const auto fallback = tree->engine.Stats("taskbar_transparency.xaml.fallback");
                            ASSERT_EQ(1U, fallback.size());
                            EXPECT_EQ(1U, fallback.front().hits);
                            if (failBackdrop)
                            {
                                // 失败后托盘仍可操作，且内嵌分支从未被写入第二份悬浮间距。
                                EXPECT_TRUE(tree->writer.reads.contains({7, PropertyId::Margin}));
                                EXPECT_TRUE(tree->writer.reads.contains({10, PropertyId::Opacity}));
                                EXPECT_FALSE(tree->writer.reads.contains({10, PropertyId::Margin}));
                                EXPECT_FALSE(tree->writer.values.contains({10, PropertyId::Opacity}));
                            }
                            EXPECT_EQ(failBackdrop ? 0U : 1U, running);
                            EXPECT_EQ(failBackdrop ? E_INVALIDARG : S_OK, lastError);
                            EXPECT_FALSE(degraded.try_acquire());
                            background.Stop();
                            background.Stop();
                            EXPECT_TRUE(tree->engine.Stats("taskbar_transparency.xaml").empty());
                            EXPECT_TRUE(tree->engine.Stats("taskbar_transparency.xaml.fallback").empty());
                            tree->host->Detach();
                        },
                        5000));
    EXPECT_EQ(S_OK, thread.Stop(5000));
}

TEST(XamlBackgroundTest, LateEmbeddedTrayRecoversOnceAndStopRemovesRules)
{
    CheckLateTray(false);
}

TEST(XamlBackgroundTest, LateEmbeddedTrayDoesNotClearBackdropFailure)
{
    CheckLateTray(true);
}
} // namespace
