#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/runtime/unload_scope.h>
#include <gp/engine/xaml/inspector.h>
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

TEST(XamlHostTest, ExternalSiteAndEngineCanArriveInEitherOrderOnlyOnce)
{
    EngineThread engine;
    for (const bool first : {false, true})
    {
        XamlHost host(engine);
        const auto connection = gp::engine::xaml::MakeExternalConnection();
        int calls = 0;
        auto accept = [&](const std::shared_ptr<TreeSession>& session) {
            ++calls;
            EXPECT_EQ(gp::engine::xaml::detail::CurrentSession(), session);
            EXPECT_FALSE(session->Closed());
            return S_OK;
        };
        if (first)
        {
            EXPECT_EQ(S_OK, connection->Subscribe(accept));
            EXPECT_EQ(0, calls);
        }
        ASSERT_EQ(S_OK, host.AttachExternal(connection));
        if (!first)
        {
            EXPECT_EQ(S_OK, connection->Subscribe(accept));
        }
        EXPECT_EQ(S_FALSE, connection->Subscribe(accept));
        host.Detach();
        EXPECT_EQ(1, calls);
    }
}

TEST(XamlHostTest, LateSiteCannotBindToNextSession)
{
    EngineThread engine;
    XamlHost host(engine);
    const auto old = gp::engine::xaml::MakeExternalConnection();
    ASSERT_EQ(S_OK, host.AttachExternal(old));
    host.Detach();
    ASSERT_EQ(S_OK, host.AttachExternal());
    EXPECT_EQ(S_FALSE, old->Subscribe([](const auto&) { return E_FAIL; }));
}

TEST(XamlHostTest, InjectedReplayAppliesOnlyAfterAdviseAndBeforeLiveChanges)
{
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    XamlHost host(engine);
    ASSERT_EQ(S_OK, host.AttachExternal(gp::engine::xaml::MakeExternalConnection()));
    const auto session = gp::engine::xaml::detail::CurrentSession();
    ASSERT_TRUE(session);
    ASSERT_EQ(S_OK, session->Post(TreeChange::Kind::Add, {1}, {}));
    ASSERT_EQ(S_OK, engine.InvokeSync([] {}, 5000));
    EXPECT_FALSE(host.Mirror().Find(1));
    session->MarkAdvised(S_OK);
    ASSERT_EQ(S_OK, session->Post(TreeChange::Kind::Remove, {1}, {}));
    ASSERT_EQ(S_OK, session->Post(TreeChange::Kind::Add, {2}, {}));
    ASSERT_EQ(S_OK, host.WaitUntilReady(5000));
    EXPECT_FALSE(host.Mirror().Find(1));
    EXPECT_TRUE(host.Mirror().Find(2));
    host.Detach();
    ASSERT_EQ(S_OK, engine.Stop(5000));
}

TEST(XamlHostTest, ExplicitUnloadWaitsForListenerAndReportsUnadviseFailure)
{
    using gp::engine::runtime::UnloadScope;
    EngineThread engine;
    for (const auto hr : {S_OK, E_FAIL})
    {
        XamlHost host(engine);
        ASSERT_EQ(S_OK, host.AttachExternal());
        auto session = gp::engine::xaml::detail::CurrentSession();
        ASSERT_TRUE(session);
        // 无 COM 的模拟订阅，按真实工作者的顺序关闭会话、完成撤销。
        ASSERT_EQ(S_OK, session->Bind({}));
        HRESULT result = E_PENDING;
        {
            UnloadScope scope([&](HRESULT value) { result = value; });
            host.Detach();
        }
        EXPECT_TRUE(session->Closed());
        EXPECT_EQ(E_PENDING, result);
        session->ListenerExited(hr);
        EXPECT_EQ(hr, result);
    }
}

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

TEST(XamlHostTest, DeferredAttachReleasesSubscriptionAndIgnoresLateEvents)
{
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    const auto test = [&] {
        std::function<void()> notify;
        std::weak_ptr<int> token;
        const auto subscribe = [&](std::function<void()> callback) {
            notify = std::move(callback);
            auto listener = std::make_shared<int>(0);
            token = listener;
            return listener;
        };
        {
            XamlHost host(engine);
            ASSERT_EQ(E_NOT_VALID_STATE, host.AttachWhenReady(subscribe));
            ASSERT_TRUE(notify);
            EXPECT_FALSE(token.expired());
            notify();
            EXPECT_EQ(S_FALSE, host.AttachWhenReady(subscribe));
            EXPECT_EQ(nullptr, ::GetModuleHandleW(L"Windows.UI.Xaml.dll"));
            host.Detach();
            EXPECT_TRUE(token.expired());
            notify();
            ASSERT_EQ(E_NOT_VALID_STATE, host.AttachWhenReady(subscribe));
            EXPECT_EQ(S_OK, host.AttachExternal());
            EXPECT_TRUE(token.expired());
        }
        notify();
    };
    ASSERT_EQ(S_OK, engine.InvokeSync(test, 5000));
    EXPECT_EQ(S_OK, engine.Stop(5000));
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

TEST(XamlHostTest, ExternalAttachAndInspectTreeOffline)
{
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    XamlHost host(engine);

    EXPECT_EQ(E_NOT_VALID_STATE, host.WaitUntilReady(10));
    ASSERT_EQ(S_OK, host.AttachExternal());
    EXPECT_EQ(S_FALSE, host.AttachExternal());
    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_TIMEOUT), host.WaitUntilReady(10));

    const auto session = gp::engine::xaml::detail::CurrentSession();
    ASSERT_TRUE(session);
    session->MarkAdvised(S_OK);
    EXPECT_EQ(S_OK, host.WaitUntilReady(1000));

    ElementNode root{10, L"Taskbar.TaskbarFrame", L"Frame", 0, {}, 101};
    root.properties[L"Visibility"] = L"Visible";
    ElementNode child{20, L"Windows.UI.Xaml.Shapes.Rectangle", L"BackgroundFill", 10, {}, 101};
    child.properties[L"Visibility"] = L"Collapsed";
    ASSERT_EQ(S_OK, host.Mirror().OnAdd(0, std::move(root)));
    ASSERT_EQ(S_OK, host.Mirror().OnAdd(10, std::move(child)));

    std::vector<gp::engine::xaml::ElementSnapshot> snapshots;
    ASSERT_EQ(S_OK, gp::engine::xaml::InspectTree(host.Mirror(), snapshots, 1000));
    ASSERT_EQ(2U, snapshots.size());
    EXPECT_EQ(10U, snapshots[0].handle);
    EXPECT_EQ(L"Taskbar.TaskbarFrame", snapshots[0].type);
    EXPECT_EQ(L"Frame", snapshots[0].name);
    EXPECT_EQ(1U, snapshots[0].childCount);
    EXPECT_EQ(L"Visible", snapshots[0].visibility);
    EXPECT_FALSE(snapshots[0].inspected);

    EXPECT_EQ(20U, snapshots[1].handle);
    EXPECT_EQ(10U, snapshots[1].parent);
    EXPECT_EQ(L"BackgroundFill", snapshots[1].name);
    EXPECT_EQ(0U, snapshots[1].childCount);
    EXPECT_EQ(L"Collapsed", snapshots[1].visibility);

    host.Detach();
    EXPECT_EQ(E_NOT_VALID_STATE, host.WaitUntilReady(10));
    EXPECT_EQ(S_OK, engine.Stop(5000));
}
} // namespace
