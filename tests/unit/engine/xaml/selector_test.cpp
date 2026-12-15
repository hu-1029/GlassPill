#include <gp/base/core/strings.h>
#include <gp/engine/xaml/selector.h>

#include <gtest/gtest.h>

#include <fstream>
#include <nlohmann/json.hpp>

namespace
{
using gp::base::core::Utf8ToWide;
using namespace gp::engine::xaml;

TEST(SelectorTest, ParsesOwnedPartsAndQualifiedProperties)
{
    auto parsed =
        ParseSelector(std::wstring(L"  Taskbar.TaskbarFrame > *#RootGrid   Rectangle[Tag='Main Bar'][Opacity=1] "));
    ASSERT_TRUE(parsed);
    const auto& parts = parsed.Value().parts;
    ASSERT_EQ(3U, parts.size());
    EXPECT_TRUE(parts[1].directChild);
    EXPECT_EQ(L"*", parts[1].type);
    EXPECT_EQ(L"RootGrid", parts[1].name);
    EXPECT_FALSE(parts[2].directChild);
    ASSERT_EQ(2U, parts[2].filters.size());
    EXPECT_EQ(L"Main Bar", parts[2].filters[0].second);
    EXPECT_TRUE(ParseSelector(L"Grid[ AutomationProperties.AutomationId = ABC ]"));
}

TEST(SelectorTest, ReportsExactZeroBasedOffsets)
{
    const std::pair<std::wstring_view, size_t> invalid[]{{L"", 0},
                                                         {L"  ", 2},
                                                         {L"> Grid", 0},
                                                         {L"Grid >", 6},
                                                         {L"Grid >> Button", 6},
                                                         {L"Grid#", 5},
                                                         {L"Grid#x#y", 6},
                                                         {L"Grid.[X=Y]", 5},
                                                         {L"Grid[=v]", 5},
                                                         {L"Grid[Tag]", 8},
                                                         {L"Grid[Tag=]", 9},
                                                         {L"Grid[Tag=Value", 14},
                                                         {L"Grid[Tag='x]", 12}};
    for (const auto& [input, position] : invalid)
    {
        SCOPED_TRACE(gp::base::core::WideToUtf8(input));
        SelectorError error;
        EXPECT_EQ(E_INVALIDARG, ParseSelector(input, error).Error());
        EXPECT_EQ(position, error.position);
        EXPECT_FALSE(error.message.empty());
    }
}

TEST(SelectorTest, MatchesTaskbarFixtureAndBacktracksPastNearerAncestor)
{
    std::ifstream input(GP_TASKBAR_FIXTURE);
    ASSERT_TRUE(input.is_open());
    const auto data = nlohmann::json::parse(input);
    ElementMirror tree;
    for (const auto& entry : data)
    {
        ElementNode node;
        node.handle = entry.at("handle").get<ElementHandle>();
        node.type = Utf8ToWide(entry.at("type").get<std::string>());
        node.name = Utf8ToWide(entry.at("name").get<std::string>());
        if (entry.contains("properties"))
        {
            for (const auto& [key, value] : entry.at("properties").items())
            {
                node.properties.emplace(Utf8ToWide(key), Utf8ToWide(value.get<std::string>()));
            }
        }
        ASSERT_EQ(S_OK, tree.OnAdd(entry.at("parent").get<ElementHandle>(), std::move(node)));
    }
    const auto matches = [&](std::wstring_view text, ElementHandle handle) {
        auto selector = ParseSelector(text);
        return selector && Matches(selector.Value(), handle, tree);
    };
    EXPECT_TRUE(
        matches(L"Taskbar.TaskbarFrame > Grid#RootGrid > Taskbar.TaskbarBackground > Rectangle#BackgroundFill", 4));
    EXPECT_TRUE(matches(L"*#RootGrid *[Visibility=Visible][Tag='Main Bar']", 4));
    EXPECT_TRUE(matches(L"Taskbar.TaskbarFrame > Grid Button#Start", 6));
    EXPECT_TRUE(matches(L"Grid#Buttons > Button *#Label", 7));
    EXPECT_FALSE(matches(L"Taskbar.TaskbarFrame > Rectangle", 4));
    EXPECT_FALSE(matches(L"Grid#Buttons Rectangle", 4));
    EXPECT_FALSE(matches(L"Rectangle[Opacity=0]", 4));
    EXPECT_FALSE(matches(L"Rectangle[Unknown=0]", 4));
    EXPECT_FALSE(matches(L"Frame#Secondary *", 4));
    EXPECT_FALSE(matches(L"*", 999));
}
} // namespace
