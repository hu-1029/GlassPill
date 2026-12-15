#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/xaml/tap_factory.h>
#include <gp/engine/xaml/xaml_host.h>

#include "tree_session.h"

#include <gtest/gtest.h>
#include <wil/com.h>

#include <memory>
#include <ocidl.h>
#include <vector>

namespace
{
using gp::engine::runtime::EngineThread;
using gp::engine::xaml::CreateTapClassFactory;
using gp::engine::xaml::ElementHandle;
using gp::engine::xaml::ElementNode;
using gp::engine::xaml::TreeChange;
using gp::engine::xaml::XamlHost;
using gp::engine::xaml::detail::TreeSession;
using gp::engine::xaml::detail::TreeState;

TEST(XamlHostTest, MissingXamlDoesNotForceLoadAndDetachClearsMirror)
{
    EngineThread engine;
    XamlHost host(engine);
    if (!::GetModuleHandleW(L"Windows.UI.Xaml.dll"))
    {
        EXPECT_EQ(E_NOT_VALID_STATE, host.Attach());
        EXPECT_EQ(nullptr, ::GetModuleHandleW(L"Windows.UI.Xaml.dll"));
    }
    EXPECT_FALSE(host.Subscribe({}));
    ASSERT_TRUE(host.Subscribe([](const TreeChange&) {}));
    ASSERT_EQ(S_OK, host.Mirror().OnAdd(0, ElementNode{1, L"Grid"}));
    host.Detach();
    host.Detach();
    EXPECT_TRUE(host.Mirror().Roots().empty());
}

TEST(XamlHostTest, FactoryRejectsAggregationAndCreatesInertTapWithoutHost)
{
    wil::com_ptr_nothrow<IClassFactory> factory;
    ASSERT_EQ(S_OK, CreateTapClassFactory(IID_PPV_ARGS(factory.put())));
    EXPECT_EQ(E_POINTER, CreateTapClassFactory(__uuidof(IClassFactory), nullptr));
    EXPECT_EQ(S_OK, factory->LockServer(TRUE));
    EXPECT_EQ(S_OK, factory->LockServer(FALSE));
    wil::com_ptr_nothrow<IObjectWithSite> tap;
    EXPECT_EQ(CLASS_E_NOAGGREGATION, factory->CreateInstance(factory.get(), IID_PPV_ARGS(tap.put())));
    EXPECT_FALSE(tap);
    ASSERT_EQ(S_OK, factory->CreateInstance(nullptr, IID_PPV_ARGS(tap.put())));
    wil::com_ptr_nothrow<IUnknown> site;
    EXPECT_EQ(E_FAIL, tap->GetSite(IID_PPV_ARGS(site.put())));
    EXPECT_FALSE(site);
    EXPECT_EQ(S_OK, tap->SetSite(nullptr));
}

TEST(XamlHostTest, TreeCallbacksRunOnEngineAndRemoveAllDescendants)
{
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    auto tree = std::make_shared<TreeState>();
    auto session = std::make_shared<TreeSession>(engine, tree);
    const auto uiThread = ::GetCurrentThreadId();
    std::vector<ElementHandle> added;
    std::vector<ElementHandle> removed;
    auto listener = std::make_shared<XamlHost::Callback>([&](const TreeChange& change) {
        EXPECT_TRUE(engine.IsCurrentThread());
        const auto node = tree->mirror.Find(change.handle);
        if (change.kind == TreeChange::Kind::Add)
        {
            ASSERT_TRUE(node);
            EXPECT_EQ(uiThread, node->threadId);
            added.push_back(change.handle);
        }
        else
        {
            EXPECT_FALSE(node);
            removed.push_back(change.handle);
        }
    });
    tree->subscribers.emplace_back(listener);
    ASSERT_EQ(S_OK, session->Post(TreeChange::Kind::Add, {1, L"Grid", L"", 0, {}, uiThread}, {}));
    ASSERT_EQ(S_OK, session->Post(TreeChange::Kind::Add, {2, L"Button", L"", 1, {}, uiThread}, 0));
    ASSERT_EQ(S_OK, session->Post(TreeChange::Kind::Remove, {1}, {}));
    ASSERT_EQ(S_OK, engine.InvokeSync([] {}, 5000));
    EXPECT_EQ((std::vector<ElementHandle>{1, 2}), added);
    EXPECT_EQ((std::vector<ElementHandle>{2, 1}), removed);
    listener.reset();
    ASSERT_EQ(S_OK, session->Post(TreeChange::Kind::Add, {3}, {}));
    ASSERT_EQ(S_OK, engine.InvokeSync([] {}, 5000));
    EXPECT_EQ(2U, added.size());
    EXPECT_TRUE(tree->mirror.Find(3));
    session->Close();
    EXPECT_TRUE(tree->mirror.Roots().empty());
    EXPECT_EQ(S_OK, engine.Stop(5000));
}

TEST(XamlHostTest, ClosingSessionDiscardsQueuedEventsBeforeReattach)
{
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    auto tree = std::make_shared<TreeState>();
    auto old = std::make_shared<TreeSession>(engine, tree);
    auto current = std::make_shared<TreeSession>(engine, tree);
    ASSERT_EQ(S_OK, engine.InvokeSync(
                        [&] {
                            EXPECT_EQ(S_OK, old->Post(TreeChange::Kind::Add, {1}, {}));
                            old->Close();
                            EXPECT_EQ(S_FALSE, old->Post(TreeChange::Kind::Add, {2}, {}));
                            EXPECT_EQ(S_OK, current->Post(TreeChange::Kind::Add, {3}, {}));
                        },
                        5000));
    ASSERT_EQ(S_OK, engine.InvokeSync([] {}, 5000));
    old->Close();
    EXPECT_EQ(std::vector<ElementHandle>{3}, tree->mirror.Roots());
    current->Close();
    EXPECT_EQ(S_OK, engine.Stop(5000));
}
} // namespace
