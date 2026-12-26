#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/os/os_info.h>
#include <gp/contracts/settings/general.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/engine/hook/hook_registry.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/runtime/feature.h>
#include <gp/engine/runtime/feature_context.h>
#include <gp/engine/runtime/service_registry.h>
#include <gp/engine/shell/shell_state.h>
#include <gp/engine/xaml/selector.h>
#include <gp/features/taskbar_transparency/factory.h>

#include "rules/taskbar_rules.h"

#include <gtest/gtest.h>

#include <memory>
#include <set>
#include <string>

namespace
{

namespace general = gp::contracts::settings::general;
namespace rules = gp::features::taskbar_transparency::rules;
namespace tb = gp::contracts::settings::taskbar_transparency;

using gp::base::config::ConfigStore;
using gp::base::config::CreateMemoryBackend;
using gp::base::os::OsInfo;
using gp::engine::runtime::FeatureContext;
using gp::engine::runtime::FeatureInfo;
using gp::engine::runtime::ServiceRegistry;
using gp::engine::xaml::ParseSelector;
using gp::features::taskbar_transparency::CreateTaskbarTransparencyFeature;

TEST(TaskbarTransparencyFeatureTest, InfoDeclaresIdentityBuildAndConflictCorrectly)
{
    const auto feature = CreateTaskbarTransparencyFeature();
    ASSERT_NE(feature, nullptr);

    const FeatureInfo& info = feature->Info();
    EXPECT_EQ(info.id, "taskbar_transparency");
    EXPECT_FALSE(info.displayName.empty());
    EXPECT_EQ(info.minBuild, 22621U);
    EXPECT_EQ(info.maxBuild, 0U);

    ASSERT_EQ(info.conflictsWith.size(), 1U);
    EXPECT_EQ(info.conflictsWith[0], "taskbar_classic");
}

TEST(TaskbarTransparencyFeatureTest, IsEnabledRequiresBothGeneralAndFeatureFlags)
{
    const auto feature = CreateTaskbarTransparencyFeature();
    ASSERT_NE(feature, nullptr);

    ConfigStore store(CreateMemoryBackend());
    EXPECT_TRUE(feature->IsEnabledInSettings(store));

    ASSERT_TRUE(SUCCEEDED(store.Set(general::kEnabled, false)));
    EXPECT_FALSE(feature->IsEnabledInSettings(store));

    ASSERT_TRUE(SUCCEEDED(store.Set(general::kEnabled, true)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kEnabled, false)));
    EXPECT_FALSE(feature->IsEnabledInSettings(store));

    ASSERT_TRUE(SUCCEEDED(store.Set(general::kEnabled, false)));
    EXPECT_FALSE(feature->IsEnabledInSettings(store));

    ASSERT_TRUE(SUCCEEDED(store.Set(general::kEnabled, true)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kEnabled, true)));
    EXPECT_TRUE(feature->IsEnabledInSettings(store));
}

TEST(TaskbarTransparencyFeatureTest, SkeletonLifecycleStartSettingsChangedAndIdempotentStop)
{
    ServiceRegistry services;
    const auto registry = std::make_shared<gp::engine::hook::HookRegistry>();
    services.Register(registry);
    ConfigStore store(CreateMemoryBackend());
    OsInfo osInfo{};
    osInfo.major = 10U;
    osInfo.build = 26100U;
    FeatureContext context("taskbar_transparency", services, store, osInfo);
    const auto feature = CreateTaskbarTransparencyFeature();
    ASSERT_NE(feature, nullptr);

    EXPECT_EQ(feature->Start(context), S_OK);
    EXPECT_TRUE(registry->IsInstalled("taskbar_transparency.dwm"));
    // 重复 Start 与热更新均不应失败。
    EXPECT_EQ(feature->Start(context), S_OK);
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kShape, gp::contracts::settings::TaskbarShape::CapsuleDock)));
    feature->OnSettingsChanged(store);

    // Stop 必须幂等且不抛异常。
    feature->Stop();
    feature->Stop();
    EXPECT_FALSE(registry->IsInstalled("taskbar_transparency.dwm"));
}

TEST(TaskbarTransparencyFeatureTest, SubscribesShellStateSourceAndHandlesSettingsUpdates)
{
    gp::engine::runtime::EngineThread engine;
    ASSERT_EQ(engine.Start(), S_OK);

    ServiceRegistry services;
    const auto registry = std::make_shared<gp::engine::hook::HookRegistry>();
    const auto shellSource = std::make_shared<gp::engine::shell::ShellStateSource>();
    services.Register(registry);
    services.Register(shellSource);

    ConfigStore store(CreateMemoryBackend());
    OsInfo osInfo{};
    osInfo.major = 10U;
    osInfo.build = 26100U;
    FeatureContext context("taskbar_transparency", services, store, osInfo);
    const auto feature = CreateTaskbarTransparencyFeature();
    ASSERT_NE(feature, nullptr);

    ASSERT_EQ(engine.InvokeSync(
                  [&] {
                      ASSERT_EQ(shellSource->Start(engine), S_OK);
                      ASSERT_EQ(feature->Start(context), S_OK);
                      EXPECT_TRUE(registry->IsInstalled("taskbar_transparency.dwm"));

                      // 状态材质热更新与结构参数热更新均应稳定通过。
                      const auto color = gp::base::config::ColorFromArgb(0xDD112233U);
                      ASSERT_TRUE(SUCCEEDED(store.Set(tb::kMaximizedColor, color)));
                      feature->OnSettingsChanged(store);

                      ASSERT_TRUE(SUCCEEDED(store.Set(tb::kHideBorder, false)));
                      feature->OnSettingsChanged(store);

                      feature->Stop();
                      EXPECT_FALSE(registry->IsInstalled("taskbar_transparency.dwm"));
                      shellSource->Stop();
                  },
                  5000),
              S_OK);
    EXPECT_EQ(engine.Stop(5000), S_OK);
}

TEST(TaskbarTransparencyRulesTest, DraftRulesSplitByBuildAndAllSelectorsParseCleanly)
{
    EXPECT_TRUE(rules::GetTaskbarRulesForBuild(22000U).empty());

    const auto rules22621 = rules::GetTaskbarRulesForBuild(22621U);
    const auto rules22631 = rules::GetTaskbarRulesForBuild(22631U);
    const auto rules26100 = rules::GetTaskbarRulesForBuild(26100U);

    ASSERT_EQ(rules22621.size(), 4U);
    ASSERT_EQ(rules22631.size(), 4U);
    ASSERT_EQ(rules26100.size(), 4U);

    // 22621/22631 共用第一组，26100 及以上使用独立规则数组。
    EXPECT_EQ(rules22621.data(), rules22631.data());
    EXPECT_NE(rules22621.data(), rules26100.data());

    const auto verifyGroup = [](auto group, uint32_t expectedMin, uint32_t expectedMax) {
        std::set<std::wstring> uniqueIds;
        for (const auto& rule : group)
        {
            EXPECT_FALSE(rule.id.empty());
            EXPECT_TRUE(uniqueIds.insert(std::wstring(rule.id)).second);
            EXPECT_EQ(rule.minBuild, expectedMin);
            EXPECT_EQ(rule.maxBuild, expectedMax);
            EXPECT_TRUE(ParseSelector(rule.selector).Ok()) << "Selector parse failed";
        }
        EXPECT_TRUE(uniqueIds.contains(std::wstring(rules::kRuleIdBackgroundFill)));
        EXPECT_TRUE(uniqueIds.contains(std::wstring(rules::kRuleIdBackgroundStroke)));
        EXPECT_TRUE(uniqueIds.contains(std::wstring(rules::kRuleIdIconContainer)));
        EXPECT_TRUE(uniqueIds.contains(std::wstring(rules::kRuleIdSystemTray)));
    };

    verifyGroup(rules22621, rules::kMinSupportedBuild, rules::kBuild23H2Max);
    verifyGroup(rules26100, rules::kBuild24H2Min, 0U);
    verifyGroup(rules::GetTaskbarRulesForBuild(26300U), 26300U, 26300U);

    for (const uint32_t build : {22621U, 26100U, 26300U})
    {
        const auto& fallback = rules::GetFallbackSelectorsForBuild(build);
        EXPECT_TRUE(ParseSelector(fallback.backgroundFill).Ok());
        EXPECT_TRUE(ParseSelector(fallback.backgroundStroke).Ok());
        EXPECT_TRUE(ParseSelector(fallback.iconContainer).Ok());
        EXPECT_TRUE(ParseSelector(fallback.systemTray).Ok());
    }
}

} // namespace
