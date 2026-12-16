#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/xaml/rule_engine.h>

#include "rule_store.h"
#include "tree_session.h"

#include <gtest/gtest.h>

#include <utility>

namespace
{
using namespace gp::engine::xaml;
using detail::RuleStore;
using Id = PropertyId;
using Key = std::pair<ElementHandle, Id>;

struct FakeWriter final : detail::IPropertyWriter
{
    struct Target final : detail::PropertyBinding
    {
        Target(FakeWriter& source, Key target) : writer(source), key(target) {}
        FakeWriter& writer;
        Key key;

        HRESULT Run(std::function<void()> task) override
        {
            if (writer.defer)
            {
                writer.queue.push_back(std::move(task));
            }
            else
            {
                task();
            }
            return S_OK;
        }

        Original ReadLocalValue() override
        {
            ++writer.reads[key];
            const auto it = writer.values.find(key);
            return {it == writer.values.end(), it == writer.values.end() ? nullptr : it->second};
        }

        void SetValue(const PropertyValue& value, TransitionSpec transition) override
        {
            writer.transitions[key] = transition;
            ++writer.writes;
            writer.values[key] = std::make_shared<PropertyValue>(value);
        }

        void SetLocalValue(const std::shared_ptr<void>& original, TransitionSpec transition) override
        {
            writer.transitions[key] = transition;
            writer.restored.push_back(key);
            writer.values[key] = std::static_pointer_cast<PropertyValue>(original);
        }

        void ClearValue(TransitionSpec transition) override
        {
            writer.transitions[key] = transition;
            writer.cleared.push_back(key);
            writer.values.erase(key);
        }
    };

    struct Watch
    {
        ElementHandle handle;
        RuleEngine::BoundsCallback notify;
    };

    std::map<Key, std::shared_ptr<PropertyValue>> values;
    std::map<Key, size_t> reads;
    std::map<Key, TransitionSpec> transitions;
    std::vector<Key> restored;
    std::vector<Key> cleared;
    std::map<ElementHandle, std::weak_ptr<Watch>> watches;
    int writes = 0;
    bool defer = false;
    std::vector<std::function<void()>> queue;

    std::shared_ptr<detail::PropertyBinding> Open(const ElementNode& node, Id property) override
    {
        if (property == Id::Fill && node.type == L"Grid")
        {
            return {};
        }
        return std::make_shared<Target>(*this, Key{node.handle, property});
    }

    std::shared_ptr<void> Observe(const ElementNode& node, RuleEngine::BoundsCallback callback) override
    {
        auto watch = std::make_shared<Watch>(Watch{node.handle, std::move(callback)});
        watches[node.handle] = watch;
        return watch;
    }

    double Number(ElementHandle handle, Id property)
    {
        return std::get<double>(*values.at({handle, property}));
    }
};

TEST(EarlyRulesTest, AddWritesOnOwningThreadBeforeReturningAndPreservesOriginal)
{
    gp::engine::runtime::EngineThread engine;
    auto tree = std::make_shared<detail::TreeState>();
    auto session = std::make_shared<detail::TreeSession>(engine, tree, true);
    FakeWriter writer;
    writer.defer = true;
    const Key key{2, Id::Opacity};
    const auto original = std::make_shared<PropertyValue>(0.9);
    writer.values[key] = original;
    RuleStore store(tree->mirror, 22621, writer);
    tree->stores.push_back(&store);
    const PropertyAction actions[]{{Id::Opacity, 0.25}};
    const ElementRule rules[]{{L"current", L"Grid > Border", 0, 0, actions}};
    ASSERT_EQ(S_OK, store.Apply("test", rules));

    // 引擎线程故意不启动，普通 Run 也只入队。只有同步路径能在返回时观测到结果。
    const auto ui = ::GetCurrentThreadId();
    ASSERT_EQ(S_OK, session->Post(TreeChange::Kind::Add, {1, L"Grid", L"", 0, {}, ui}, {}));
    ASSERT_EQ(S_OK, session->Post(TreeChange::Kind::Add, {2, L"Border", L"", 1, {}, ui}, 0));
    EXPECT_TRUE(writer.queue.empty());
    EXPECT_EQ(0.25, writer.Number(2, Id::Opacity));
    EXPECT_EQ(1U, writer.reads[key]);
    ASSERT_EQ(S_OK, store.Remove("test"));
    ASSERT_EQ(1U, writer.queue.size());
    writer.queue.front()();
    EXPECT_EQ(original, writer.values.at(key));
    tree->stores.clear();
    session->Close();
}

class RuleEngineTest : public testing::Test
{
  protected:
    ElementMirror tree;
    FakeWriter writer;
    RuleStore store{tree, 22621, writer};

    void SetUp() override
    {
        ASSERT_EQ(S_OK, tree.OnAdd(0, {1, L"Grid", L"Main"}));
        ASSERT_EQ(S_OK, tree.OnAdd(1, {2, L"Border", L"Panel"}));
    }

    void Add(ElementHandle handle, ElementHandle parent, std::wstring type)
    {
        ASSERT_EQ(S_OK, tree.OnAdd(parent, {handle, std::move(type)}));
        store.OnChange({TreeChange::Kind::Add, handle});
    }
};

TEST_F(RuleEngineTest, PerElementUpdatesRestoreOmittedPropertiesWithoutWritingOtherHits)
{
    Add(3, 1, L"Border");
    const ElementRule rules[]{{L"panel", L"Grid > Border", 0, 0, {}}};
    ASSERT_EQ(S_OK, store.Apply("local", rules));
    EXPECT_EQ(store.Stats("local").front().elements, (std::vector<ElementHandle>{2, 3}));
    const PropertyAction first[]{{Id::Opacity, 0.0}, {Id::Width, 200.0}};
    const PropertyAction second[]{{Id::Opacity, 0.5}};
    EXPECT_EQ(E_NOT_SET, store.SetElementValues("local", L"panel", 1, first, {}));
    ASSERT_EQ(S_OK, store.SetElementValues("local", L"panel", 2, first, {}));
    EXPECT_FALSE(writer.values.contains({3, Id::Opacity}));
    ASSERT_EQ(S_OK, store.SetElementValues("local", L"panel", 3, second, {}));
    ASSERT_EQ(S_OK, store.SetElementValues("local", L"panel", 2, second, {120}));
    EXPECT_FALSE(writer.values.contains({2, Id::Width}));
    EXPECT_EQ(writer.transitions.at({2, Id::Width}).durationMs, 120U);
    ASSERT_EQ(S_OK, store.SetElementValues("local", L"panel", 2, {}, {}));
    EXPECT_FALSE(writer.values.contains({2, Id::Opacity}));
    EXPECT_EQ(0.5, writer.Number(3, Id::Opacity));
    EXPECT_EQ(S_OK, store.Remove("local"));
    EXPECT_TRUE(writer.values.empty());
}

TEST_F(RuleEngineTest, BuildRangeIsInclusiveAndNewElementsAreMatchedOnce)
{
    const PropertyAction actions[]{{Id::Opacity, 0.25}};
    const ElementRule rules[]{
        {L"future", L"*", 26100, 0, actions},
        {L"old", L"*", 0, 22620, actions},
        {L"current", L"Grid > Border", 22621, 22621, actions},
    };
    ASSERT_EQ(S_OK, store.Apply("test", rules));
    EXPECT_EQ(1, writer.writes);
    Add(3, 1, L"Border");
    Add(3, 1, L"Border");
    EXPECT_EQ(2, writer.writes);
    const auto stats = store.Stats("test");
    ASSERT_EQ(3U, stats.size());
    EXPECT_EQ(0U, stats[0].hits);
    EXPECT_EQ(0U, stats[1].hits);
    EXPECT_EQ(2U, stats[2].hits);
    EXPECT_EQ(0.25, writer.Number(3, Id::Opacity));
    ASSERT_EQ(S_OK, tree.OnRemove(3));
    store.OnChange({TreeChange::Kind::Remove, 3});
    EXPECT_EQ(1U, store.Stats("test").at(2).hits);
    EXPECT_EQ(S_OK, store.Remove("test"));
    EXPECT_EQ((std::vector<Key>{{2, Id::Opacity}}), writer.cleared);
}

TEST_F(RuleEngineTest, FirstSnapshotAndReverseRestorationPreserveLocalNullAndUnset)
{
    const Key opacity{2, Id::Opacity};
    const Key background{2, Id::Background};
    const auto original = std::make_shared<PropertyValue>(0.85);
    writer.values[opacity] = original;
    writer.values[background] = nullptr;
    const PropertyAction first[]{{Id::Opacity, 0.1}, {Id::Width, 120.0}, {Id::Background, gp::base::config::Color{}}};
    const PropertyAction last[]{{Id::Opacity, 0.6}, {Id::Height, 48.0}};
    const ElementRule rules[]{{L"first", L"Border", 0, 0, first}, {L"last", L"*#Panel", 0, 0, last}};
    ASSERT_EQ(S_OK, store.Apply("test", rules));
    EXPECT_EQ(1U, writer.reads[opacity]);
    EXPECT_EQ(0.6, writer.Number(2, Id::Opacity));
    EXPECT_EQ(S_OK, store.Remove("test"));
    EXPECT_EQ((std::vector<Key>{background, opacity}), writer.restored);
    EXPECT_EQ((std::vector<Key>{{2, Id::Height}, {2, Id::Width}}), writer.cleared);
    EXPECT_EQ(original, writer.values.at(opacity));
    EXPECT_EQ(nullptr, writer.values.at(background));
    EXPECT_EQ(S_FALSE, store.Remove("test"));
}

TEST_F(RuleEngineTest, OwnersRevealPreviousLayerAndIgnoreInvalidActions)
{
    const PropertyAction first[]{{Id::Fill, gp::base::config::Color{}}, {Id::Opacity, false}, {Id::Width, 80.0}};
    const PropertyAction next[]{{Id::Width, 100.0}};
    const ElementRule a[]{{L"base", L"Grid", 0, 0, first}};
    const ElementRule b[]{{L"top", L"Grid", 0, 0, next}};
    EXPECT_EQ(S_OK, store.Apply("a", a));
    EXPECT_EQ(1, writer.writes);
    EXPECT_EQ(S_OK, store.Apply("b", b));
    EXPECT_EQ(100.0, writer.Number(1, Id::Width));
    EXPECT_EQ(S_OK, store.Remove("b"));
    EXPECT_EQ(80.0, writer.Number(1, Id::Width));
    EXPECT_TRUE(writer.cleared.empty());
    EXPECT_EQ(1U, writer.reads.at({1, Id::Width}));
    EXPECT_EQ(S_OK, store.Apply("b", b));
    EXPECT_EQ(S_OK, store.Remove("a"));
    EXPECT_EQ(100.0, writer.Number(1, Id::Width));
    EXPECT_EQ(S_OK, store.Remove("b"));
    EXPECT_EQ(1U, writer.cleared.size());
}

TEST_F(RuleEngineTest, UpdatesReuseHitsAndCopyActionsForFutureElements)
{
    {
        std::wstring selector = L"Border";
        const PropertyAction initial[]{{Id::Opacity, 0.5}, {Id::Width, 90.0}};
        const ElementRule rules[]{{L"panel", selector, 0, 0, initial}};
        ASSERT_EQ(S_OK, store.Apply("test", rules));
    }
    const ElementRule broken[]{{L"bad", L"Grid >", 0, 0, {}}};
    EXPECT_EQ(E_INVALIDARG, store.Apply("test", broken));
    // 模拟新节点已在镜像但通知尚未到达。更新操作不能重新扫描。
    ASSERT_EQ(S_OK, tree.OnAdd(1, {3, L"Border"}));
    const PropertyAction update[]{{Id::Width, 130.0}};
    ASSERT_EQ(S_OK, store.Update("test", L"panel", update));
    EXPECT_EQ(3, writer.writes);
    EXPECT_EQ(130.0, writer.Number(2, Id::Width));
    EXPECT_FALSE(writer.values.contains({3, Id::Width}));
    store.OnChange({TreeChange::Kind::Add, 3});
    EXPECT_EQ(130.0, writer.Number(3, Id::Width));
    EXPECT_EQ(0.5, writer.Number(3, Id::Opacity));
}

TEST_F(RuleEngineTest, TransitionsOnlyAffectCurrentHitsAndAnimatableProperties)
{
    const PropertyAction actions[]{{Id::Opacity, 0.2},
                                   {Id::Visibility, false},
                                   {Id::Margin, Thickness{}},
                                   {Id::CornerRadius, CornerRadius{}},
                                   {Id::Width, 90.0},
                                   {Id::HorizontalAlignment, int32_t{2}},
                                   {Id::Background, HostBackdropAcrylicSpec{{}, 0.8, 0.6}},
                                   {Id::BorderBrush, gp::base::config::Color{}}};
    const ElementRule rules[]{{L"panel", L"Border", 0, 0, actions}};
    writer.values[{2, Id::Width}] = std::make_shared<PropertyValue>(50.0);
    ASSERT_EQ(S_OK, store.Apply("test", rules));
    ASSERT_EQ(S_OK, store.Update("test", L"panel", actions, {300, TransitionSpec::Easing::Accelerate}));
    Add(3, 1, L"Border");
    for (const auto id : {Id::Opacity, Id::Margin, Id::CornerRadius, Id::Width, Id::Background, Id::BorderBrush})
    {
        EXPECT_EQ(300U, writer.transitions.at({2, id}).durationMs);
        EXPECT_EQ(TransitionSpec::Easing::Accelerate, writer.transitions.at({2, id}).easing);
        EXPECT_EQ(0U, writer.transitions.at({3, id}).durationMs);
    }
    EXPECT_EQ(0U, writer.transitions.at({2, Id::Visibility}).durationMs);
    EXPECT_EQ(0U, writer.transitions.at({2, Id::HorizontalAlignment}).durationMs);
    ASSERT_EQ(S_OK, store.Update("test", L"panel", actions, {}));
    EXPECT_EQ(0U, writer.transitions.at({2, Id::Width}).durationMs);
    ASSERT_EQ(S_OK, store.Remove("test", {150}));
    EXPECT_EQ(150U, writer.transitions.at({2, Id::Width}).durationMs);
    EXPECT_EQ(50.0, writer.Number(2, Id::Width));
    EXPECT_EQ(150U, writer.transitions.at({2, Id::Margin}).durationMs);
    EXPECT_FALSE(writer.values.contains({2, Id::Margin}));
    EXPECT_EQ(0U, writer.transitions.at({2, Id::Visibility}).durationMs);
}

TEST_F(RuleEngineTest, AnimatedRemovalRevealsPreviousOwnerWithoutReplacingSnapshot)
{
    const PropertyAction first[]{{Id::Opacity, 0.1}};
    const PropertyAction last[]{{Id::Opacity, 0.9}};
    const ElementRule a[]{{L"panel", L"Border", 0, 0, first}};
    const ElementRule b[]{{L"panel", L"Border", 0, 0, last}};
    ASSERT_EQ(S_OK, store.Apply("a", a));
    ASSERT_EQ(S_OK, store.Apply("b", b));
    ASSERT_EQ(S_OK, store.Remove("b", {240}));
    EXPECT_EQ(240U, writer.transitions.at({2, Id::Opacity}).durationMs);
    EXPECT_EQ(0.1, writer.Number(2, Id::Opacity));
    EXPECT_EQ(1U, writer.reads.at({2, Id::Opacity}));
}

TEST_F(RuleEngineTest, RemovalCancelsPendingWritesAndReleasesOriginalOnUiQueue)
{
    const Key key{2, Id::Opacity};
    writer.values[key] = std::make_shared<PropertyValue>(0.8);
    const std::weak_ptr<PropertyValue> original = writer.values.at(key);
    const PropertyAction actions[]{{Id::Opacity, 0.1}};
    const ElementRule rules[]{{L"panel", L"Border", 0, 0, actions}};
    ASSERT_EQ(S_OK, store.Apply("test", rules));
    ASSERT_EQ(1, writer.writes);
    writer.defer = true;
    ASSERT_EQ(S_OK, store.Update("test", L"panel", actions));
    ASSERT_EQ(S_OK, tree.OnRemove(2));
    store.OnChange({TreeChange::Kind::Remove, 2});
    ASSERT_EQ(2U, writer.queue.size());
    EXPECT_FALSE(original.expired());
    writer.queue[0]();
    EXPECT_EQ(1, writer.writes);
    EXPECT_FALSE(original.expired());
    writer.queue[1]();
    EXPECT_TRUE(original.expired());
    EXPECT_TRUE(writer.restored.empty());
    EXPECT_TRUE(writer.cleared.empty());
}

TEST_F(RuleEngineTest, BoundsFollowNewElementsAndStopOnRemoval)
{
    int calls = 0;
    ASSERT_EQ(S_OK, store.Observe("watch", L"Grid Border", [&](ElementHandle handle, RECT bounds) {
        EXPECT_EQ(3U, handle);
        EXPECT_EQ(40, bounds.right);
        ++calls;
    }));
    EXPECT_FALSE(writer.watches[2].expired());
    Add(3, 1, L"Border");
    ASSERT_FALSE(writer.watches[3].expired());
    writer.watches[3].lock()->notify(3, RECT{0, 0, 40, 32});
    EXPECT_EQ(1, calls);
    ASSERT_EQ(S_OK, tree.OnRemove(3));
    store.OnChange({TreeChange::Kind::Remove, 3});
    EXPECT_TRUE(writer.watches[3].expired());
    ASSERT_EQ(S_OK, store.Remove("watch"));
    EXPECT_TRUE(writer.watches[2].expired());
}

TEST_F(RuleEngineTest, LateParentAndReparentReevaluateDescendants)
{
    const PropertyAction actions[]{{Id::Width, 50.0}};
    const ElementRule rules[]{{L"item", L"Grid Button", 0, 0, actions}};
    ASSERT_EQ(S_OK, store.Apply("test", rules));
    Add(4, 3, L"Button");
    EXPECT_EQ(0, writer.writes);
    Add(3, 1, L"Border");
    EXPECT_EQ(1, writer.writes);
    Add(3, 0, L"Border");
    EXPECT_EQ(1U, writer.cleared.size());
}

TEST(RuleEnginePublicTest, PublicApiOwnsRulesAndSkipsMissingUiContext)
{
    gp::engine::runtime::EngineThread thread;
    XamlHost host(thread);
    ASSERT_EQ(S_OK, host.Mirror().OnAdd(0, {1, L"Border"}));
    RuleEngine engine(host, 26100);
    const PropertyAction actions[]{{Id::Background, HostBackdropAcrylicSpec{{30, 40, 50, 255}, 0.5, 0.6}}};
    const ElementRule rules[]{{L"acrylic", L"Border", 0, 0, actions}};
    ASSERT_EQ(S_OK, engine.ApplyRuleSet("test", rules));
    EXPECT_EQ(1U, engine.Stats("test").at(0).hits);
    EXPECT_EQ(S_OK, engine.UpdateValues("test", L"acrylic", actions));
    EXPECT_EQ(S_OK, engine.UpdateValues("test", L"acrylic", actions, {160}));
    EXPECT_EQ(S_OK, engine.RemoveRuleSet("test", {100}));
    EXPECT_EQ(S_FALSE, engine.RemoveRuleSet("test"));
    EXPECT_TRUE(engine.Stats("test").empty());
}
} // namespace
