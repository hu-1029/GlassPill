#include <gp/base/core/strings.h>
#include <gp/engine/xaml/element_mirror.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <vector>

namespace
{
namespace xaml = gp::engine::xaml;
using Json = nlohmann::json;

void LoadNode(const Json& source, xaml::ElementHandle parent, xaml::ElementMirror& mirror,
              std::set<xaml::ElementHandle>& handles, size_t& inspected)
{
    ASSERT_TRUE(source.is_object());
    for (const auto* field : {"handle", "type", "name", "threadId", "inspected", "actualWidth", "actualHeight",
                              "opacity", "visibility", "margin", "background", "fill", "childCount", "children"})
    {
        ASSERT_TRUE(source.contains(field)) << field;
    }
    ASSERT_TRUE(source.at("children").is_array());
    const auto handle = source.at("handle").get<xaml::ElementHandle>();
    ASSERT_NE(0U, handle);
    ASSERT_TRUE(handles.insert(handle).second) << "Duplicate handle " << handle;
    ASSERT_EQ(source.at("childCount").get<size_t>(), source.at("children").size());
    ASSERT_FALSE(source.at("type").get<std::string>().empty());
    for (const auto* property : {"actualWidth", "actualHeight", "opacity"})
    {
        ASSERT_TRUE(source.at(property).is_number());
    }
    for (const auto* edge : {"left", "top", "right", "bottom"})
    {
        ASSERT_TRUE(source.at("margin").at(edge).is_number());
    }
    for (const auto* property : {"background", "fill"})
    {
        const auto& brush = source.at(property);
        ASSERT_TRUE(brush.is_null() || brush.is_object());
        if (!brush.is_null())
        {
            ASSERT_TRUE(brush.at("type").is_string());
            ASSERT_TRUE(brush.at("opacity").is_number());
        }
    }
    inspected += source.at("inspected").get<bool>() ? 1U : 0U;
    xaml::ElementNode node;
    node.handle = handle;
    node.type = gp::base::core::Utf8ToWide(source.at("type").get<std::string>());
    node.name = gp::base::core::Utf8ToWide(source.at("name").get<std::string>());
    node.threadId = source.at("threadId").get<DWORD>();
    ASSERT_EQ(S_OK, mirror.OnAdd(parent, node));
    std::vector<xaml::ElementHandle> children;
    for (const auto& child : source.at("children"))
    {
        ASSERT_NO_FATAL_FAILURE(LoadNode(child, handle, mirror, handles, inspected));
        children.push_back(child.at("handle").get<xaml::ElementHandle>());
    }
    const auto actual = mirror.Find(handle);
    ASSERT_TRUE(actual.has_value());
    EXPECT_EQ(parent, actual->parent);
    EXPECT_EQ(node.type, actual->type);
    EXPECT_EQ(node.name, actual->name);
    EXPECT_EQ(node.threadId, actual->threadId);
    EXPECT_EQ(children, mirror.Children(handle));
}

TEST(ElementMirrorBaselineTest, LoadsEveryRealWin11CaptureWithCompleteParentChildRelations)
{
    size_t fixtures = 0;
    for (const auto& entry : std::filesystem::directory_iterator(GP_REAL_XAML_FIXTURES))
    {
        const auto filename = entry.path().filename().string();
        if (!filename.starts_with("win11-") || entry.path().extension() != ".json")
        {
            continue;
        }
        SCOPED_TRACE(filename);
        ++fixtures;
        std::ifstream input(entry.path());
        ASSERT_TRUE(input.is_open());
        const auto document = Json::parse(input);
        ASSERT_EQ(1, document.at("schemaVersion"));
        ASSERT_EQ("real-capture", document.at("provenance").at("kind"));
        ASSERT_TRUE(document.at("filter").is_null());
        ASSERT_GE(document.at("os").at("build").get<uint32_t>(), 22621U);
        ASSERT_EQ(filename, "win11-" + std::to_string(document.at("os").at("build").get<uint32_t>()) + "." +
                                std::to_string(document.at("os").at("ubr").get<uint32_t>()) + ".json");
        const auto& roots = document.at("roots");
        ASSERT_TRUE(roots.is_array());
        ASSERT_FALSE(roots.empty());
        xaml::ElementMirror mirror;
        std::set<xaml::ElementHandle> handles;
        std::vector<xaml::ElementHandle> expectedRoots;
        size_t inspected = 0;
        for (const auto& root : roots)
        {
            ASSERT_NO_FATAL_FAILURE(LoadNode(root, 0, mirror, handles, inspected));
            expectedRoots.push_back(root.at("handle").get<xaml::ElementHandle>());
        }
        EXPECT_EQ(expectedRoots, mirror.Roots());
        EXPECT_EQ(roots.size(), document.at("stats").at("rootCount").get<size_t>());
        EXPECT_EQ(handles.size(), document.at("stats").at("totalElements").get<size_t>());
        EXPECT_EQ(handles.size(), document.at("stats").at("exportedElements").get<size_t>());
        EXPECT_EQ(inspected, document.at("stats").at("inspectedElements").get<size_t>());
        EXPECT_GT(inspected, 0U);
        for (const auto root : expectedRoots)
        {
            ASSERT_EQ(S_OK, mirror.OnRemove(root));
        }
        EXPECT_TRUE(mirror.Roots().empty());
        for (const auto handle : handles)
        {
            EXPECT_FALSE(mirror.Find(handle).has_value());
        }
    }
    EXPECT_GT(fixtures, 0U) << "Real captures must not silently disappear";
}
} // namespace
