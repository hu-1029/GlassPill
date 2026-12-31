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
        ASSERT_EQ(group.size(), build == 26300U ? 3U : 2U);
        const auto& fallback = rules::GetFallbackSelectorsForBuild(build);
        const std::array alternatives{fallback.backgroundFill, fallback.backgroundStroke, fallback.screenEdgeStroke};
        for (size_t index = 0; index < group.size(); ++index)
        {
            const auto& rule = group[index];
            SCOPED_TRACE(gp::base::core::WideToUtf8(rule.id));
            ASSERT_LE(rule.minBuild, build);
            ASSERT_TRUE(rule.maxBuild == 0 || build <= rule.maxBuild);
            for (const auto text : {rule.selector, alternatives.at(index)})
            {
                const auto selector = xaml::ParseSelector(text);
                ASSERT_TRUE(selector.Ok());
                size_t hits = 0;
                for (const auto handle : handles)
                {
                    hits += xaml::Matches(selector.Value(), handle, mirror) ? 1U : 0U;
                }
                EXPECT_GE(hits, 1U) << gp::base::core::WideToUtf8(text);
                // 当前单屏基线的每个目标都唯一；阻止误命中浮层或按钮内部的同名背景。
                if (build == 26300U && document.at("os").at("ubr") == 9974U)
                {
                    EXPECT_EQ(hits, 1U);
                }
            }
        }
    }
    EXPECT_GT(captures, 0U);
}

TEST(TaskbarRealRulesTest, ReinstallMatchesBackgroundFromBothContentRootsWithoutTray)
{
    // 重装从内容根回放。两种布局分别以外层 Grid 或 TaskbarFrame 为根，主线只依赖背景和边框。
    for (const bool outerGrid : {false, true})
    {
        xaml::ElementMirror mirror;
        if (outerGrid)
        {
            ASSERT_EQ(S_OK, mirror.OnAdd(0, {1, L"Windows.UI.Xaml.Controls.Grid"}));
        }
        ASSERT_EQ(S_OK, mirror.OnAdd(outerGrid ? 1U : 0U, {2, L"Taskbar.TaskbarFrame", L"TaskbarFrame"}));
        ASSERT_EQ(S_OK, mirror.OnAdd(2, {3, L"Grid", L"RootGrid"}));
        ASSERT_EQ(S_OK, mirror.OnAdd(3, {4, L"Taskbar.TaskbarBackground", L"BackgroundControl"}));
        ASSERT_EQ(S_OK, mirror.OnAdd(4, {5, L"Grid"}));
        ASSERT_EQ(S_OK, mirror.OnAdd(5, {6, L"Rectangle", L"BackgroundFill"}));
        ASSERT_EQ(S_OK, mirror.OnAdd(5, {7, L"Rectangle", L"BackgroundStroke"}));
        ASSERT_EQ(S_OK, mirror.OnAdd(3, {8, L"Rectangle", L"ScreenEdgeStroke"}));
        ASSERT_EQ(S_OK, mirror.OnAdd(3, {9, L"Rectangle", L"BackgroundFill"}));
        const auto group = rules::GetTaskbarRulesForBuild(26300U);
        ASSERT_EQ(3U, group.size());
        for (size_t i = 0; i < group.size(); ++i)
        {
            const auto selector = xaml::ParseSelector(group[i].selector);
            ASSERT_TRUE(selector.Ok());
            EXPECT_TRUE(xaml::Matches(selector.Value(), 6U + i, mirror));
            EXPECT_FALSE(xaml::Matches(selector.Value(), 9, mirror));
        }
    }
}
} // namespace
