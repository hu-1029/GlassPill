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
using tb::detail::Appearance;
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

TEST(XamlBackgroundTest, OnlyOverridesBackgroundAndOptionalStroke)
{
    Appearance style{{}, true};
    for (const auto part : {Part::Fill, Part::Stroke})
    {
        EXPECT_TRUE(ElementActions(part, style).empty());
    }
    for (const auto effect : {TaskbarEffect::Transparent, TaskbarEffect::SolidColor, TaskbarEffect::Acrylic})
    {
        style.effect.type = effect;
        EXPECT_EQ(Value<double>(ElementActions(Part::Fill, style), PropertyId::Opacity), 0);
        EXPECT_EQ(Value<double>(ElementActions(Part::Stroke, style), PropertyId::Opacity), 0);
    }
    style.hideBorder = false;
    EXPECT_TRUE(ElementActions(Part::Stroke, style).empty());
}

TEST(XamlBackgroundTest, HandoffKeepsNativeFillUntilDwmIsReady)
{
    Appearance style{{TaskbarEffect::Acrylic}, true, tb::Phase::Cover};
    EXPECT_DOUBLE_EQ(Value<double>(ElementActions(Part::Fill, style), PropertyId::Opacity), 1);
    style.effect = {};
    style.phase = tb::Phase::Restore;
    EXPECT_DOUBLE_EQ(Value<double>(ElementActions(Part::Fill, style), PropertyId::Opacity), 1);
    style.phase = tb::Phase::Normal;
    EXPECT_TRUE(ElementActions(Part::Fill, style).empty());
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
        ASSERT_EQ(S_OK, background.SetAppearance(monitor, transparent, {}));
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
        ASSERT_EQ(S_OK, background.SetAppearance(monitor, {}, {160}, tb::Phase::Restore, [] {}));
        EXPECT_DOUBLE_EQ(1.0, writer.Number(3, PropertyId::Opacity));
        ASSERT_EQ(S_OK, background.SetAppearance(monitor, {}, {}));
        EXPECT_EQ(original, writer.values.at(fill));
        EXPECT_EQ(1U, writer.reads[fill]);
        ASSERT_EQ(S_OK, tree->Add(7, L"Rectangle", 2, L"BackgroundFill"));
        EXPECT_FALSE(writer.values.contains({7, PropertyId::Opacity}));

        desktop = transparent;
        background.OnSettingsChanged(settings);
        ASSERT_EQ(S_OK, background.SetAppearance(monitor, transparent, {}));
        EXPECT_DOUBLE_EQ(0.0, writer.Number(3, PropertyId::Opacity));
        ASSERT_EQ(S_OK, background.SetAppearance(monitor, {}, {}, tb::Phase::Restore));
        EXPECT_EQ(original, writer.values.at(fill));
        ASSERT_EQ(S_OK, background.SetAppearance(monitor, transparent, {}));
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
        // 图标容器不再参与背景规则或几何跟踪。
        ASSERT_EQ(S_OK, tree->Add(20, L"Taskbar.TaskbarFrame"));
        ASSERT_EQ(S_OK, tree->Add(21, L"Grid", 20, L"RootGrid"));
        ASSERT_EQ(S_OK, tree->Add(22, L"Taskbar.TaskbarCollapsibleView", 21));
        background.OnSettingsChanged(settings);
        EXPECT_FALSE(writer.watches.contains(22));
        EXPECT_FALSE(writer.reads.contains({22, PropertyId::Margin}));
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
                            EXPECT_EQ(engine->Stats("taskbar_transparency.xaml").size(), 2U);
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

TEST(XamlBackgroundTest, LateEdgeStrokeRecoversOnceAndTrayIsUntouched)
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
    EXPECT_EQ(S_OK, thread.InvokeSync(
                        [&] {
                            ASSERT_EQ(S_OK, tree->host->AttachExternal());
                            ASSERT_EQ(S_OK, background.Start(context, settings));
                            EXPECT_EQ(tree->engine.Stats("taskbar_transparency.xaml").size(), 3U);
                            EXPECT_TRUE(tree->engine.Stats("taskbar_transparency.xaml.fallback").empty());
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
        ASSERT_EQ(S_OK, tree->Add(9, L"ContentPresenter", 8));
        ASSERT_EQ(S_OK, tree->Add(10, L"SystemTray.SystemTrayFrame", 9));
        ASSERT_EQ(S_OK, tree->Add(11, L"Taskbar.TaskbarBackground", 6, L"BackgroundControl"));
        ASSERT_EQ(S_OK, tree->Add(12, L"Grid", 11));
        ASSERT_EQ(S_OK, tree->Add(13, L"Rectangle", 12, L"BackgroundFill"));
        ASSERT_EQ(S_OK, tree->Add(14, L"Rectangle", 12, L"BackgroundStroke"));
        background.OnSettingsChanged(settings);
        EXPECT_EQ(0U, running);
        EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), lastError);
        // 最后一条边线到达后，通过真实订阅回调解除降级。
        ASSERT_EQ(S_OK, tree->Add(15, L"Rectangle", 6, L"ScreenEdgeStroke"));
    };
    EXPECT_EQ(S_OK, thread.InvokeSync(load, 5000));
    EXPECT_TRUE(resolved.try_acquire_for(2s));
    EXPECT_EQ(S_OK, thread.InvokeSync(
                        [&] {
                            background.OnSettingsChanged(settings);
                            EXPECT_FALSE(tree->writer.reads.contains({7, PropertyId::Margin}));
                            EXPECT_FALSE(tree->writer.reads.contains({10, PropertyId::Opacity}));
                            EXPECT_FALSE(tree->writer.reads.contains({10, PropertyId::Margin}));
                            EXPECT_TRUE(tree->writer.watches.empty());
                            EXPECT_EQ(1U, running);
                            EXPECT_EQ(S_OK, lastError);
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
} // namespace
