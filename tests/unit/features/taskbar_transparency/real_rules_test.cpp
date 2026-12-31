#include <gp/base/core/strings.h>
#include <gp/engine/xaml/selector.h>

#include "rules/taskbar_rules.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <set>

namespace
{
namespace xaml = gp::engine::xaml;
namespace rules = gp::features::taskbar_transparency::rules;

void Load(const nlohmann::json& source, xaml::ElementHandle parent, xaml::ElementMirror& mirror,
          std::set<xaml::ElementHandle>& handles)
{
    xaml::ElementNode node;
    node.handle = source.at("handle").get<xaml::ElementHandle>();
    node.type = gp::base::core::Utf8ToWide(source.at("type").get<std::string>());
    node.name = gp::base::core::Utf8ToWide(source.at("name").get<std::string>());
    node.threadId = source.at("threadId").get<DWORD>();
    ASSERT_TRUE(handles.insert(node.handle).second);
    ASSERT_EQ(S_OK, mirror.OnAdd(parent, node));
    for (const auto& child : source.at("children"))
    {
        ASSERT_NO_FATAL_FAILURE(Load(child, node.handle, mirror, handles));
    }
}

TEST(TaskbarRealRulesTest, EveryRequiredRuleMatchesEveryRealCapture)
{
    size_t captures = 0;
    for (const auto& entry : std::filesystem::directory_iterator(GP_REAL_XAML_FIXTURES))
    {
        if (!entry.path().filename().string().starts_with("win11-") || entry.path().extension() != ".json")
        {
            continue;
        }
        ++captures;
        SCOPED_TRACE(entry.path().filename().string());
        std::ifstream stream(entry.path());
        ASSERT_TRUE(stream.is_open());
        const auto document = nlohmann::json::parse(stream);
        ASSERT_EQ("real-capture", document.at("provenance").at("kind"));
        const auto build = document.at("os").at("build").get<uint32_t>();
        xaml::ElementMirror mirror;
        std::set<xaml::ElementHandle> handles;
        for (const auto& root : document.at("roots"))
        {
            ASSERT_NO_FATAL_FAILURE(Load(root, 0, mirror, handles));
        }
        const auto group = rules::GetTaskbarRulesForBuild(build);
        ASSERT_GE(group.size(), 4U);
        const auto& fallback = rules::GetFallbackSelectorsForBuild(build);
        const std::array alternatives{fallback.backgroundFill, fallback.backgroundStroke, fallback.iconContainer,
                                      fallback.systemTray, fallback.screenEdgeStroke};
        for (size_t index = 0; index < group.size(); ++index)
        {
            const auto& rule = group[index];
            SCOPED_TRACE(gp::base::core::WideToUtf8(rule.id));
            ASSERT_LE(rule.minBuild, build);
            ASSERT_TRUE(rule.maxBuild == 0 || build <= rule.maxBuild);
            size_t total = 0;
            const bool separatePaths = build == 26300U && rule.id == rules::kRuleIdSystemTray;
            for (const auto text : {rule.selector, alternatives.at(index)})
            {
                const auto selector = xaml::ParseSelector(text);
                ASSERT_TRUE(selector.Ok());
                size_t hits = 0;
                for (const auto handle : handles)
                {
                    if (xaml::Matches(selector.Value(), handle, mirror))
                    {
                        if (separatePaths && text == rule.selector)
                            EXPECT_TRUE(rules::IsSiblingTray(mirror, handle));
                        ++hits;
                    }
                }
                total += hits;
                if (!separatePaths)
                {
                    EXPECT_GE(hits, 1U) << gp::base::core::WideToUtf8(text);
                }
                // 当前单屏基线的每个目标都唯一；阻止误命中浮层或按钮内部的同名背景。
                if (build == 26300U && document.at("os").at("ubr") == 9974U)
                {
                    EXPECT_EQ(hits, separatePaths && text != rule.selector ? 0U : 1U);
                }
            }
            EXPECT_GE(total, 1U);
        }
    }
    EXPECT_GT(captures, 0U);
}

TEST(TaskbarRealRulesTest, ReplayedSiblingTrayRequiresTaskbarInTheSameGrid)
{
    const auto selector = xaml::ParseSelector(rules::kTaskbarRulesBuild26300[3].selector);
    ASSERT_TRUE(selector.Ok());
    xaml::ElementMirror mirror;
    ASSERT_EQ(S_OK, mirror.OnAdd(0, {1, L"Windows.UI.Xaml.Controls.Grid"}));
    ASSERT_EQ(S_OK, mirror.OnAdd(1, {2, L"SystemTray.SystemTrayFrame"}));
    EXPECT_TRUE(xaml::Matches(selector.Value(), 2, mirror));
    ASSERT_EQ(S_OK, mirror.OnAdd(0, {3, L"Windows.UI.Xaml.Controls.Grid"}));
    ASSERT_EQ(S_OK, mirror.OnAdd(3, {4, L"Taskbar.TaskbarFrame", L"TaskbarFrame"}));
    EXPECT_FALSE(rules::IsSiblingTray(mirror, 2));
    ASSERT_EQ(S_OK, mirror.OnAdd(1, {5, L"Taskbar.TaskbarFrame", L"TaskbarFrame"}));
    EXPECT_TRUE(rules::IsSiblingTray(mirror, 2));
    ASSERT_EQ(S_OK, mirror.OnRemove(5));
    EXPECT_FALSE(rules::IsSiblingTray(mirror, 2));
}

TEST(TaskbarRealRulesTest, EmbeddedTray26300MatchesOnlyTheObservedBranchInEitherArrivalOrder)
{
    // 按 26300.10251 现场类型链构造最小树，额外添加同名的非任务栏节点。
    constexpr std::array path{L"Windows.UI.Xaml.Hosting.DesktopWindowXamlSource",
                              L"Windows.UI.Xaml.Internal.RootScrollViewer",
                              L"Windows.UI.Xaml.Controls.ScrollContentPresenter",
                              L"Windows.UI.Xaml.Controls.Border",
                              L"Taskbar.TaskbarFrame",
                              L"Windows.UI.Xaml.Controls.Grid",
                              L"Microsoft.UI.Xaml.Controls.ItemsRepeater",
                              L"Taskbar.TaskbarExtensionElement",
                              L"Windows.UI.Xaml.Controls.ContentPresenter",
                              L"SystemTray.SystemTrayFrame"};
    const auto primary = xaml::ParseSelector(rules::kTaskbarRulesBuild26300[3].selector);
    const auto embedded = xaml::ParseSelector(rules::GetFallbackSelectorsForBuild(26300).systemTray);
    ASSERT_TRUE(primary.Ok());
    ASSERT_TRUE(embedded.Ok());
    // 系统订阅从宿主开始，重装只回放内容根及其子树。
    for (const size_t first : {0U, 4U})
    {
        for (const bool reverse : {false, true})
        {
            xaml::ElementMirror mirror;
            for (size_t i = 0; i < path.size() - first; ++i)
            {
                const auto index = reverse ? path.size() - 1 - i : first + i;
                ASSERT_EQ(S_OK, mirror.OnAdd(index == first ? 0 : index, {index + 1, path[index]}));
            }
            ASSERT_EQ(S_OK, mirror.OnAdd(7, {11, L"Windows.UI.Xaml.Controls.ContentPresenter"}));
            ASSERT_EQ(S_OK, mirror.OnAdd(11, {12, path.back()}));
            EXPECT_FALSE(xaml::Matches(primary.Value(), 10, mirror));
            EXPECT_TRUE(xaml::Matches(embedded.Value(), 10, mirror));
            EXPECT_FALSE(xaml::Matches(embedded.Value(), 12, mirror));
        }
    }
}
} // namespace
