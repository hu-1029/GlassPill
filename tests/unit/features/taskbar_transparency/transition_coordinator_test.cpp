#include "transition_coordinator.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <utility>
#include <vector>

namespace
{
using namespace gp::features::taskbar_transparency;
using gp::contracts::settings::TaskbarEffect;
using gp::contracts::settings::TaskbarShape;

constexpr VisualTarget kGlass{TaskbarShape::FullWidth, {TaskbarEffect::Acrylic}};
constexpr VisualTarget kClear{TaskbarShape::FullWidth, {TaskbarEffect::Transparent}};
constexpr VisualTarget kDock{TaskbarShape::CapsuleDock, {TaskbarEffect::Blur}};

enum class Action
{
    Clear,
    Dwm,
    Xaml
};

struct Call
{
    uint32_t time;
    HMONITOR monitor;
    Action action;
    Phase phase = Phase::Normal;
    uint32_t duration = 0;

    bool operator==(const Call&) const = default;
};

class FakeLayers final : public TransitionExecutor
{
  public:
    uint32_t now = 0;
    std::vector<Call> calls;
    std::vector<Completion> pending;
    VisualTarget dwm{};
    int ids[2]{};
    HMONITOR first = reinterpret_cast<HMONITOR>(&ids[0]);
    HMONITOR second = reinterpret_cast<HMONITOR>(&ids[1]);

    void ClearRegion(HMONITOR monitor) override
    {
        calls.push_back({now, monitor, Action::Clear});
    }

    void ApplyDwm(HMONITOR monitor, VisualTarget target) override
    {
        dwm = target;
        calls.push_back({now, monitor, Action::Dwm});
    }

    void ApplyXaml(HMONITOR monitor, VisualTarget, Phase phase, uint32_t duration, Completion done) override
    {
        calls.push_back({now, monitor, Action::Xaml, phase, duration});
        if (done)
        {
            pending.push_back(std::move(done));
        }
    }
};

TEST(TransitionCoordinatorTest, RestoresOnlyWhenTheUiActuallyFinishes)
{
    FakeLayers layers;
    const auto m = layers.first;
    TransitionCoordinator coordinator(layers);
    coordinator.Change(m, kGlass, 160);
    layers.now = 200;
    coordinator.Change(m, {}, 160);
    EXPECT_EQ(layers.dwm.effect, kGlass.effect);
    ASSERT_EQ(layers.pending.size(), 1U);
    layers.now = 387;
    layers.pending.front()();
    EXPECT_EQ(layers.dwm.effect.type, TaskbarEffect::SystemDefault);
    EXPECT_EQ(layers.calls, (std::vector<Call>{{0, m, Action::Dwm},
                                               {0, m, Action::Xaml, Phase::Normal, 160},
                                               {200, m, Action::Xaml, Phase::Restore, 160},
                                               {387, m, Action::Dwm},
                                               {387, m, Action::Xaml}}));
}

TEST(TransitionCoordinatorTest, ShapeHandoffsKeepHitTestingOpenUntilContractionEnds)
{
    FakeLayers layers;
    const auto m = layers.first;
    TransitionCoordinator coordinator(layers);
    coordinator.Change(m, kDock, 180);
    ASSERT_TRUE(layers.dwm.IsCapsule());
    ASSERT_EQ(layers.pending.size(), 1U);
    layers.now = 180;
    layers.pending[0]();
    layers.now = 300;
    coordinator.Change(m, kGlass, 120);
    EXPECT_TRUE(layers.dwm.IsCapsule());
    EXPECT_EQ(coordinator.Target(m, {}).effect, kGlass.effect);
    ASSERT_EQ(layers.pending.size(), 2U);
    layers.now = 420;
    layers.pending[1]();
    EXPECT_EQ(layers.dwm.effect, kGlass.effect);
    EXPECT_EQ(layers.calls, (std::vector<Call>{{0, m, Action::Dwm},
                                               {0, m, Action::Xaml, Phase::Contract, 180},
                                               {180, m, Action::Xaml},
                                               {300, m, Action::Clear},
                                               {300, m, Action::Xaml, Phase::Expand, 120},
                                               {420, m, Action::Dwm},
                                               {420, m, Action::Xaml}}));
}

TEST(TransitionCoordinatorTest, ReversalRetargetsWithoutAnIntermediateSnapOrStaleRestore)
{
    FakeLayers layers;
    const auto m = layers.first;
    TransitionCoordinator coordinator(layers);
    coordinator.Change(m, kGlass, 0);
    coordinator.Change(m, {}, 200);
    layers.now = 50;
    coordinator.Change(m, kDock, 200);
    layers.now = 90;
    coordinator.Change(m, kClear, 200);
    layers.now = 130;
    coordinator.Change(m, kDock, 200);
    ASSERT_EQ(layers.pending.size(), 4U);
    const auto count = layers.calls.size();
    for (size_t i = 0; i < 3; ++i)
    {
        layers.pending[i]();
    }
    EXPECT_EQ(layers.calls.size(), count);
    EXPECT_TRUE(layers.dwm.IsCapsule());
    EXPECT_EQ(layers.calls.back(), (Call{130, m, Action::Xaml, Phase::Contract, 200}));
    EXPECT_FALSE(std::ranges::any_of(
        layers.calls, [](const Call& call) { return call.time && call.action == Action::Xaml && !call.duration; }));
    layers.pending[3]();
    EXPECT_EQ(layers.calls.size(), count + 1);
}

TEST(TransitionCoordinatorTest, RebuildThemeAndRemovalAreMonitorLocal)
{
    FakeLayers layers;
    TransitionCoordinator coordinator(layers);
    coordinator.Change(layers.first, kDock, 140);
    coordinator.Change(layers.second, kGlass, 0);
    coordinator.Change(layers.second, {}, 140);
    layers.calls.clear();
    coordinator.Refresh(layers.second, true);
    EXPECT_TRUE(layers.calls.empty());
    coordinator.Refresh(layers.first, true);
    EXPECT_EQ(layers.calls, (std::vector<Call>{{0, layers.first, Action::Dwm}, {0, layers.first, Action::Xaml}}));
    coordinator.Refresh(layers.second, false);
    EXPECT_EQ(layers.dwm.effect.type, TaskbarEffect::SystemDefault);
    coordinator.Change(layers.first, kClear, 100);
    coordinator.Forget(layers.first);
    EXPECT_EQ(coordinator.Target(layers.first, kGlass).effect, kGlass.effect);
    layers.calls.clear();
    for (const auto& done : layers.pending)
    {
        done();
    }
    EXPECT_TRUE(layers.calls.empty());
}

TEST(TransitionCoordinatorTest, OptionalCoverStraddlesTheDwmSwitchAndStopInvalidatesCallbacks)
{
    FakeLayers layers;
    TransitionCoordinator coordinator(layers, true);
    coordinator.Change(layers.first, kGlass, 0);
    coordinator.Change(layers.first, kClear, 200);
    ASSERT_EQ(layers.pending.size(), 1U);
    EXPECT_EQ(layers.calls.back(), (Call{0, layers.first, Action::Xaml, Phase::Cover, 60}));
    EXPECT_EQ(layers.dwm.effect, kGlass.effect);
    layers.now = 60;
    layers.pending[0]();
    EXPECT_EQ(layers.dwm.effect, kClear.effect);
    EXPECT_EQ(layers.calls.back(), (Call{60, layers.first, Action::Xaml, Phase::Normal, 60}));
    coordinator.Change(layers.first, {}, 100);
    coordinator.Stop();
    layers.calls.clear();
    layers.pending.back()();
    EXPECT_TRUE(layers.calls.empty());
}
} // namespace
