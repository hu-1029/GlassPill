#include <gp/engine/xaml/element_mirror.h>

#include <gtest/gtest.h>

#include <atomic>
#include <barrier>
#include <thread>
#include <vector>

namespace
{
using gp::engine::xaml::ElementHandle;
using gp::engine::xaml::ElementMirror;
using gp::engine::xaml::ElementNode;
using Handles = std::vector<ElementHandle>;

ElementNode Node(ElementHandle handle, const wchar_t* type, const wchar_t* name = L"", DWORD threadId = 42)
{
    return {handle, type, name, 0, {}, threadId};
}

TEST(ElementMirrorTest, TracksMultipleRootsOrderAncestorsAndSubtreeRemoval)
{
    ElementMirror tree;
    ASSERT_EQ(S_OK, tree.OnAdd(0, Node(1, L"Taskbar.TaskbarFrame")));
    ASSERT_EQ(S_OK, tree.OnAdd(1, Node(2, L"Grid", L"RootGrid")));
    ASSERT_EQ(S_OK, tree.OnAdd(2, Node(3, L"Border", L"Background")));
    ASSERT_EQ(S_OK, tree.OnAdd(3, Node(4, L"Rectangle")));
    ASSERT_EQ(S_OK, tree.OnAdd(2, Node(5, L"Button", L"Start"), 0));
    ASSERT_EQ(S_OK, tree.OnAdd(0, Node(6, L"Taskbar.TaskbarFrame", L"", 88)));
    EXPECT_EQ((Handles{1, 6}), tree.Roots());
    EXPECT_EQ((Handles{5, 3}), tree.Children(2));
    EXPECT_EQ((Handles{3, 2, 1}), tree.Ancestors(4));
    EXPECT_TRUE(tree.Ancestors(1).empty());

    const auto snapshot = tree.Find(2);
    ASSERT_TRUE(snapshot);
    EXPECT_EQ(1U, snapshot->parent);
    EXPECT_EQ(L"RootGrid", snapshot->name);
    EXPECT_EQ(L"Grid", snapshot->type);
    EXPECT_EQ(42U, snapshot->threadId);
    ASSERT_TRUE(tree.Find(6));
    EXPECT_EQ(88U, tree.Find(6)->threadId);

    Handles removed;
    EXPECT_EQ(S_OK, tree.OnRemove(3, &removed));
    EXPECT_EQ((Handles{4, 3}), removed);
    EXPECT_EQ(Handles{5}, tree.Children(2));
    EXPECT_FALSE(tree.Find(3));
    EXPECT_FALSE(tree.Find(4));
    EXPECT_EQ((Handles{5, 3}), snapshot->children);
    EXPECT_EQ(S_FALSE, tree.OnRemove(4, &removed));
    EXPECT_TRUE(removed.empty());
    EXPECT_EQ(S_OK, tree.OnRemove(1));
    EXPECT_EQ(Handles{6}, tree.Roots());
    EXPECT_FALSE(tree.Find(2));
    EXPECT_FALSE(tree.Find(5));
    tree.Clear();
    EXPECT_TRUE(tree.Roots().empty());
    EXPECT_FALSE(tree.Find(6));
}

TEST(ElementMirrorTest, HandlesLateParentsDuplicateAddReparentAndCycles)
{
    ElementMirror tree;
    EXPECT_EQ(E_INVALIDARG, tree.OnAdd(0, Node(0, L"Grid")));
    ASSERT_EQ(S_OK, tree.OnAdd(2, Node(3, L"Button")));
    EXPECT_FALSE(tree.Find(2));
    EXPECT_TRUE(tree.Ancestors(3).empty());
    ASSERT_EQ(S_OK, tree.OnAdd(1, Node(2, L"Grid")));
    ASSERT_EQ(S_OK, tree.OnAdd(0, Node(1, L"Frame")));
    ASSERT_EQ(S_OK, tree.OnAdd(1, Node(2, L"Grid", L"Updated")));
    EXPECT_EQ(Handles{2}, tree.Children(1));
    EXPECT_EQ(Handles{3}, tree.Children(2));
    EXPECT_EQ(E_INVALIDARG, tree.OnAdd(3, Node(1, L"Frame")));
    EXPECT_EQ((Handles{2, 1}), tree.Ancestors(3));

    ASSERT_EQ(S_OK, tree.OnAdd(0, Node(2, L"Grid")));
    EXPECT_TRUE(tree.Children(1).empty());
    EXPECT_EQ((Handles{1, 2}), tree.Roots());
    EXPECT_EQ(Handles{2}, tree.Ancestors(3));
    ASSERT_EQ(S_OK, tree.OnRemove(1));
    EXPECT_TRUE(tree.Find(3));
}

TEST(ElementMirrorTest, ConcurrentReadersSeeCompleteSnapshotsDuringWrites)
{
    ElementMirror tree;
    ASSERT_EQ(S_OK, tree.OnAdd(0, Node(1, L"Root")));
    std::atomic<bool> valid{true};
    std::barrier start(5);
    std::vector<std::jthread> readers;
    for (int i = 0; i < 4; ++i)
    {
        readers.emplace_back([&] {
            start.arrive_and_wait();
            for (int n = 0; n < 1500; ++n)
            {
                const auto root = tree.Find(1);
                const auto child = tree.Find(2);
                const auto chain = tree.Ancestors(2);
                // 不同查询之间允许写入，仅对每次查询自己的快照验证不变量。
                if (!root || (!root->children.empty() && root->children != Handles{2}) ||
                    (child && (child->parent != 1 || child->name != L"Background")) ||
                    (!chain.empty() && chain != Handles{1}) || tree.Roots() != Handles{1})
                {
                    valid.store(false);
                }
            }
        });
    }
    start.arrive_and_wait();
    for (int i = 0; i < 1500; ++i)
    {
        ASSERT_EQ(S_OK, tree.OnAdd(1, Node(2, L"Border", L"Background")));
        ASSERT_EQ(S_OK, tree.OnRemove(2));
    }
    readers.clear();
    EXPECT_TRUE(valid.load());
    EXPECT_TRUE(tree.Children(1).empty());
}
} // namespace
