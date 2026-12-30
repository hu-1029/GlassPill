#include "reinstall.h"
#include "tree_relay.h"

#include <gtest/gtest.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>

#include <atomic>
#include <future>

namespace
{
using namespace gp::engine::xaml::detail;

struct Target : winrt::implements<Target, winrt::Windows::Foundation::IClosable>
{
    void Close() {}
};

struct Sink : winrt::implements<Sink, IVisualTreeServiceCallback, IElementSink>
{
    HRESULT STDMETHODCALLTYPE OnVisualTreeChange(ParentChildRelation, VisualElement element,
                                                 VisualMutationType) noexcept override
    {
        last = element.Handle;
        thread = ::GetCurrentThreadId();
        ++calls;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnAdd(ParentChildRelation relation, VisualElement element,
                                    ::IInspectable* target) noexcept override
    {
        received = target;
        return OnVisualTreeChange(relation, element, VisualMutationType::Add);
    }
    std::atomic<::IInspectable*> received{};
    std::atomic<InstanceHandle> last{};
    std::atomic<DWORD> thread{};
    std::atomic<int> calls{};
};

struct Apartment
{
    Apartment()
    {
        winrt::init_apartment();
    }
    ~Apartment()
    {
        winrt::uninit_apartment();
    }
};

TEST(TreeRelayTest, UpgradeReplaysLiveNodesOnOriginalQueueWithoutSecondSystemEnumeration)
{
    Apartment apartment;
    auto controller = winrt::Windows::System::DispatcherQueueController::CreateOnDedicatedThread();
    auto queue = controller.DispatcherQueue();
    winrt::com_ptr<IVisualTreeServiceCallback> observer;
    auto oldSink = winrt::make_self<Sink>();
    auto newSink = winrt::make_self<Sink>();
    int subscribed = 0;
    int revoked = 0;
    auto subscribe = [&](auto* value) {
        ++subscribed;
        observer.copy_from(value);
        return S_OK;
    };
    auto unsubscribe = [&](auto*) {
        ++revoked;
        return S_OK;
    };
    winrt::com_ptr<ITreeRelay> first, second;
    auto item = winrt::make_self<Target>().as<::IInspectable>();
    ASSERT_EQ(S_OK,
              SubscribeTree(oldSink.get(), first, subscribe, unsubscribe, [&](InstanceHandle, ::IInspectable** value) {
                  item.copy_to(value);
                  return S_OK;
              }));
    auto notify = [&](InstanceHandle handle, VisualMutationType mutation) {
        std::promise<DWORD> done;
        auto future = done.get_future();
        EXPECT_TRUE(queue.TryEnqueue([&, handle, mutation] {
            if (handle)
            {
                VisualElement node{};
                node.Handle = handle;
                EXPECT_EQ(S_OK, observer->OnVisualTreeChange({}, node, mutation));
            }
            done.set_value(::GetCurrentThreadId());
        }));
        return future.get();
    };
    const auto owner = notify(1, VisualMutationType::Add);
    ASSERT_EQ(S_OK, first->Suspend());
    notify(1, VisualMutationType::Remove);
    notify(2, VisualMutationType::Add);
    ASSERT_EQ(S_FALSE,
              SubscribeTree(newSink.get(), second, subscribe, unsubscribe, {}, std::chrono::seconds(30), true));
    notify(0, VisualMutationType::Add);
    EXPECT_EQ(1, oldSink->calls.load());
    EXPECT_EQ(1, newSink->calls.load());
    EXPECT_EQ(2U, newSink->last.load());
    EXPECT_EQ(item.get(), newSink->received.load());
    ASSERT_EQ(S_OK, second->Suspend());
    auto thirdSink = winrt::make_self<Sink>();
    winrt::com_ptr<ITreeRelay> third;
    ASSERT_EQ(S_FALSE, SubscribeTree(thirdSink.get(), third, subscribe, unsubscribe));
    notify(0, VisualMutationType::Add);
    EXPECT_EQ(item.get(), thirdSink->received.load());
    EXPECT_EQ(owner, newSink->thread.load());
    notify(3, VisualMutationType::Add);
    EXPECT_EQ(2, thirdSink->calls.load());
    EXPECT_EQ(S_OK, third->Stop());
    EXPECT_EQ(S_FALSE, first->Stop());
    EXPECT_EQ(1, subscribed);
    EXPECT_EQ(1, revoked);
    controller.ShutdownQueueAsync().get();
}

TEST(TreeRelayTest, ReinstallAfterUnsubscribeNeverEnumeratesExistingDesktop)
{
    Apartment apartment;
    EXPECT_TRUE(IsLoaderImage(L"GlassLoader.dll"));
    EXPECT_TRUE(IsLoaderImage(L"GLASSLOADER.1.0.2.12.DLL"));
    EXPECT_FALSE(IsLoaderImage(L"OtherGlassLoader.dll"));
    EXPECT_FALSE(IsLoaderImage(L"GlassLoader.dll.bak"));
    auto sink = winrt::make_self<Sink>();
    winrt::com_ptr<ITreeRelay> relay;
    int calls = 0;
    auto advise = [&](auto*) {
        ++calls;
        return S_OK;
    };
    auto revoke = [](auto*) { return S_OK; };
    ASSERT_EQ(S_OK, SubscribeTree(sink.get(), relay, advise, revoke));
    ASSERT_EQ(S_OK, relay->Stop());
    relay = nullptr;
    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED),
              SubscribeTree(sink.get(), relay, advise, revoke, {}, std::chrono::seconds(30), true));
    EXPECT_FALSE(relay);
    EXPECT_EQ(1, calls);
}

TEST(TreeRelayTest, InterruptedUpgradeRevokesSubscriptionOnce)
{
    Apartment apartment;
    auto sink = winrt::make_self<Sink>();
    auto revoked = std::make_shared<std::promise<void>>();
    auto result = revoked->get_future();
    winrt::com_ptr<ITreeRelay> relay;
    ASSERT_EQ(S_OK, SubscribeTree(
                        sink.get(), relay, [](auto*) { return S_OK; },
                        [revoked](auto*) {
                            revoked->set_value();
                            return S_OK;
                        },
                        {}, std::chrono::milliseconds(50)));
    ASSERT_EQ(S_OK, relay->Suspend());
    EXPECT_EQ(std::future_status::ready, result.wait_for(std::chrono::seconds(5)));
    EXPECT_EQ(S_FALSE, relay->Stop());
}
} // namespace
