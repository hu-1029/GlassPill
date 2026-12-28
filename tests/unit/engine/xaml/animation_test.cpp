#include <gp/engine/runtime/unload_scope.h>

#include "transition.h"
#include "ui_dispatcher.h"

#include <gtest/gtest.h>

#include <chrono>
#include <limits>
#include <utility>
#include <vector>

namespace
{
using namespace gp::engine::xaml;
using detail::UiDispatcher;
using gp::engine::runtime::UnloadScope;
using namespace std::chrono_literals;

struct FakeQueue
{
    bool closed = false;
    std::vector<UiDispatcher::Task> posted;

    std::shared_ptr<UiDispatcher> Bind(DWORD id)
    {
        return UiDispatcher::Bind(id, this, [this](UiDispatcher::Task task) {
            if (closed)
            {
                return false;
            }
            posted.push_back(std::move(task));
            return true;
        });
    }

    void Drain()
    {
        auto batch = std::exchange(posted, {});
        for (const auto& task : batch)
        {
            task();
        }
    }
};

TEST(UiDispatcherTest, BatchesPerThreadInOrderAndSeparatesReentrantTasks)
{
    FakeQueue first;
    FakeQueue second;
    const auto a = first.Bind(1);
    const auto b = second.Bind(2);
    const auto same = first.Bind(1);
    EXPECT_EQ(a, same);
    std::vector<int> calls;
    ASSERT_EQ(S_OK, a->RunOn(1, [&] {
        calls.push_back(1);
        EXPECT_EQ(S_OK, a->RunOn(1, [&] { calls.push_back(4); }));
    }));
    ASSERT_EQ(S_OK, b->RunOn(2, [&] { calls.push_back(3); }));
    ASSERT_EQ(S_OK, same->RunOn(1, [&] { calls.push_back(2); }));
    EXPECT_EQ(RPC_E_WRONG_THREAD, a->RunOn(2, [] {}));
    EXPECT_TRUE(calls.empty());
    EXPECT_EQ(1U, first.posted.size());
    EXPECT_EQ(1U, second.posted.size());
    first.Drain();
    EXPECT_EQ((std::vector<int>{1, 2}), calls);
    ASSERT_EQ(1U, first.posted.size());
    second.Drain();
    first.Drain();
    EXPECT_EQ((std::vector<int>{1, 2, 3, 4}), calls);
}

TEST(UiDispatcherTest, ClosedQueueDropsTasksAndThreadIdReuseDoesNotRedirectOldElements)
{
    FakeQueue original;
    FakeQueue replacement;
    const auto old = original.Bind(7);
    int calls = 0;
    ASSERT_EQ(S_OK, old->RunOn(7, [&] { ++calls; }));
    original.posted.clear();
    original.closed = true;
    const auto current = replacement.Bind(7);
    EXPECT_NE(old, current);
    EXPECT_EQ(RO_E_CLOSED, old->RunOn(7, [&] { ++calls; }));
    ASSERT_EQ(S_OK, current->RunOn(7, [&] { ++calls; }));
    replacement.Drain();
    EXPECT_EQ(1, calls);
}

TEST(UiDispatcherTest, UnloadWaitsForEveryQueueIncludingAlreadyPostedBatch)
{
    FakeQueue first;
    FakeQueue second;
    auto a = first.Bind(1);
    auto b = second.Bind(2);
    int writes = 0;
    HRESULT result = E_PENDING;
    ASSERT_EQ(S_OK, a->RunOn(1, [&] { ++writes; }));
    {
        UnloadScope scope([&](HRESULT hr) { result = hr; });
        EXPECT_TRUE(UnloadScope::Active());
        ASSERT_EQ(S_OK, a->RunOn(1, [&] { ++writes; }));
        ASSERT_EQ(S_OK, b->RunOn(2, [&] { ++writes; }));
        ASSERT_EQ(1U, first.posted.size());
    }
    EXPECT_FALSE(UnloadScope::Active());
    second.Drain();
    EXPECT_EQ(E_PENDING, result);
    first.Drain();
    EXPECT_EQ(3, writes);
    EXPECT_EQ(S_OK, result);
}

TEST(UiDispatcherTest, UnloadRejectsClosedDroppedAndFaultingRestores)
{
    FakeQueue queue;
    auto target = queue.Bind(3);
    HRESULT result = E_PENDING;
    {
        UnloadScope scope([&](HRESULT hr) { result = hr; });
        ASSERT_EQ(S_OK, target->RunOn(3, [] {}));
    }
    queue.posted.clear();
    EXPECT_EQ(RO_E_CLOSED, result);
    result = E_PENDING;
    {
        UnloadScope scope([&](HRESULT hr) { result = hr; });
        queue.closed = true;
        ASSERT_EQ(RO_E_CLOSED, target->RunOn(3, [] {}));
    }
    EXPECT_EQ(RO_E_CLOSED, result);
    result = E_PENDING;
    {
        UnloadScope scope([&](HRESULT hr) { result = hr; });
        queue.closed = false;
        ASSERT_EQ(S_OK, target->RunOn(3, [] { throw std::bad_alloc(); }));
        queue.Drain();
        EXPECT_EQ(E_PENDING, result);
    }
    EXPECT_TRUE(FAILED(result));
    EXPECT_NE(E_PENDING, result);
}

TEST(TransitionTest, DurationUsesWideHundredNanosecondTicks)
{
    EXPECT_EQ(0, detail::Duration({}).count());
    EXPECT_EQ(160000, detail::Duration({16}).count());
    EXPECT_EQ(42949672950000LL, detail::Duration({std::numeric_limits<uint32_t>::max()}).count());
}

TEST(TransitionTest, GroupSurvivesUntilTheLastAnimatedPropertyIsReleased)
{
    TransitionSpec batch{180};
    batch.group = std::make_shared<int>(0);
    const std::weak_ptr<void> group = batch.group;
    auto opacity = detail::ForProperty(PropertyId::Opacity, batch);
    auto margin = detail::ForProperty(PropertyId::Margin, batch);
    EXPECT_FALSE(detail::ForProperty(PropertyId::Visibility, batch).group);
    batch = {};
    opacity = {};
    EXPECT_FALSE(group.expired());
    margin = {};
    EXPECT_TRUE(group.expired());
}

TEST(TransitionTest, CubicEaseMatchesStoryboardAndClampsElapsedTime)
{
    using Easing = TransitionSpec::Easing;
    EXPECT_EQ(Easing::Decelerate, TransitionSpec{}.easing);
    EXPECT_DOUBLE_EQ(1.0, detail::Progress({}, 0ms));
    EXPECT_DOUBLE_EQ(0.0, detail::Progress({200}, -1ms));
    EXPECT_DOUBLE_EQ(1.0, detail::Progress({200}, 201ms));
    EXPECT_DOUBLE_EQ(0.5, detail::Progress({200, Easing::Linear}, 100ms));
    EXPECT_DOUBLE_EQ(0.875, detail::Progress({200}, 100ms));
    EXPECT_DOUBLE_EQ(0.125, detail::Progress({200, Easing::Accelerate}, 100ms));
}
} // namespace
