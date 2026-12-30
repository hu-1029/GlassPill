#include <gp/services/activity/activity.h>

#include <gtest/gtest.h>

#include <cstdio>

namespace
{
using namespace gp::contracts::ipc;
using namespace gp::services::activity;
using gp::contracts::settings::ProbeOutcome;
constexpr DisplayEpoch kEpoch{21, 9};

DisplaySnapshot Screens()
{
    DisplaySnapshot s{};
    s.epoch = kEpoch;
    s.build = 26100;
    s.architecture = IMAGE_FILE_MACHINE_AMD64;
    s.status = S_OK;
    s.count = 2;
    for (uint32_t i = 0; i < s.count; ++i)
    {
        auto& t = s.targets[i];
        t.bounds = t.work = i ? DisplayRect{0, 0, 2560, 1440} : DisplayRect{-1920, -50, 0, 1030};
        t.work.bottom -= 40;
        t.source[0] = i ? L'B' : L'A';
        t.primary = i;
        t.dpi = i ? 144 : 96;
        t.refreshNumerator = 60;
        t.refreshDenominator = 1;
        t.identity = kDisplayUnsupported;
    }
    return s;
}

Observation Active()
{
    Observation input{};
    input.foreground = input.power = input.session = input.animation = input.presence = input.notification = S_OK;
    return input;
}

TEST(ActivityPolicyTest, BorderlessSwitchSpanningPartialAndClonedSources)
{
    ActivityPolicy policy;
    auto s = Screens();
    s.targets[2] = s.targets[1];
    ++s.count;
    auto input = Active();
    input.notificationFullscreen = true;
    ASSERT_EQ(policy.Start(s, input), S_OK);
    const auto check = [&](uint32_t left, uint32_t right) {
        ASSERT_EQ(policy.Update(kEpoch, input), S_OK);
        EXPECT_EQ(policy.Read(kEpoch, L"A").Value().reasons, left);
        EXPECT_EQ(policy.Read(kEpoch, L"B").Value().reasons, right);
    };
    check(0, 0);
    input.notification = E_ACCESSDENIED;
    input.visible = true;
    input.frame = s.targets[0].bounds;
    check(Fullscreen, 0);
    input.frame = s.targets[1].work;
    check(0, 0);
    input.frame = s.targets[1].bounds;
    check(0, Fullscreen);
    --input.frame.right;
    check(0, 0);
    input.frame = {INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX};
    check(Fullscreen, Fullscreen);
    input.visible = false;
    check(0, 0);
    EXPECT_EQ(policy.Read(kEpoch, L"C").Error(), HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    EXPECT_EQ(policy.SetManual(kEpoch, L"C", true), HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
}

TEST(ActivityPolicyTest, OverlappingReasonsAndIndependentManualScopes)
{
    ActivityPolicy policy;
    auto input = Active();
    ASSERT_EQ(policy.Start(Screens(), input), S_OK);
    ASSERT_EQ(policy.SetManual(kEpoch, L"B", true), S_OK);
    ASSERT_EQ(policy.SetManual(kEpoch, {}, true), S_OK);
    input.locked = input.remote = input.saver = input.suspended = true;
    input.idle = input.lowBattery = input.reducedMotion = true;
    ASSERT_EQ(policy.Update(kEpoch, input), S_OK);
    EXPECT_EQ(policy.Read(kEpoch, L"A").Value().reasons,
              Locked | Remote | Saver | Suspended | Idle | LowBattery | ReducedMotion | Manual);
    input.suspended = input.locked = false;
    ASSERT_EQ(policy.SetManual(kEpoch, {}, false), S_OK);
    ASSERT_EQ(policy.Update(kEpoch, input), S_OK);
    EXPECT_EQ(policy.Read(kEpoch, L"A").Value().reasons, Remote | Saver | Idle | LowBattery | ReducedMotion);
    ASSERT_EQ(policy.Update(kEpoch, Active()), S_OK);
    EXPECT_EQ(policy.Read(kEpoch, L"A").Value().blocked, 0U);
    EXPECT_EQ(policy.Read(kEpoch, L"B").Value().reasons, Manual);
    ASSERT_EQ(policy.SetManual(kEpoch, L"B", false), S_OK);
    EXPECT_EQ(policy.Read(kEpoch, L"B").Value().blocked, 0U);
}

TEST(ActivityPolicyTest, FailedUnsupportedVerifiedAndReprobeAfterBuildChange)
{
    ActivityPolicy policy;
    auto s = Screens();
    s.count = 33;
    EXPECT_EQ(policy.Start(s, Active()), E_INVALIDARG);
    s = Screens();
    auto input = Active();
    input.locked = true;
    ASSERT_EQ(policy.Start(s, input), S_OK);
    input.locked = false;
    input.session = E_ACCESSDENIED;
    input.power = kDisplayUnsupported;
    input.visible = true;
    ASSERT_EQ(policy.Update(kEpoch, input), S_OK);
    EXPECT_EQ(policy.Read(kEpoch, L"A").Value().reasons, Locked | Unavailable);
    const auto session = policy.Inspect(kEpoch, Capability::Session).Value();
    EXPECT_EQ(session.outcome, ProbeOutcome::Failed);
    EXPECT_EQ(session.status, E_ACCESSDENIED);
    EXPECT_EQ(policy.Inspect(kEpoch, Capability::Power).Value().outcome, ProbeOutcome::Unsupported);
    EXPECT_EQ(policy.Inspect(kEpoch, Capability::Foreground).Value().status, E_INVALIDARG);
    EXPECT_EQ(policy.Inspect(kEpoch, Capability::Presence).Value().outcome, ProbeOutcome::Verified);
    EXPECT_EQ(policy.Inspect(kEpoch, Capability::Count).Error(), E_INVALIDARG);
    policy.Stop();
    policy.Stop();
    EXPECT_FALSE(policy.Read(kEpoch, L"A"));
    ++s.epoch.generation;
    ++s.build;
    ++s.revision;
    ASSERT_EQ(policy.Start(s, {}), S_OK);
    EXPECT_EQ(policy.Update(kEpoch, Active()), kDisplayStale);
    EXPECT_FALSE(policy.Inspect(kEpoch, Capability::Power));
    EXPECT_EQ(policy.SetManual(kEpoch, {}, true), kDisplayStale);
    EXPECT_EQ(policy.Inspect(s.epoch, Capability::Power).Value().outcome, ProbeOutcome::Failed);
    ASSERT_EQ(policy.Update(s.epoch, Active()), S_OK);
    const auto probe = policy.Inspect(s.epoch, Capability::Power).Value();
    EXPECT_EQ(probe.outcome, ProbeOutcome::Verified);
    EXPECT_EQ(probe.build, s.build);
    EXPECT_EQ(probe.revision, s.revision);
    EXPECT_EQ(policy.Read(s.epoch, L"A").Value().blocked, 0U);
}

TEST(ActivityPolicyTest, ReplayFailureAndUndoWithIndependentFrameCounters)
{
    ActivityPolicy policy;
    auto input = Active();
    const auto s = Screens();
    ASSERT_EQ(policy.Start(s, input), S_OK);
    ActivityGate gates[2]{};
    uint32_t running[]{kContinuousWork, kContinuousWork};
    uint32_t frames[]{0, 0};
    const auto step = [&](uint32_t ticks) {
        ASSERT_EQ(policy.Update(kEpoch, input), S_OK);
        for (uint32_t i = 0; i < 2; ++i)
        {
            const auto& target = s.targets[i];
            const auto state = policy.Read(kEpoch, target.source).Value();
            const auto change = gates[i].Plan(state, target, kEpoch, running[i]).Value();
            running[i] = (running[i] & ~change.pause) | change.resume;
            ASSERT_EQ(gates[i].Confirm(state.sequence, change.pause | change.resume), S_OK);
            if (running[i] & Presenting)
                frames[i] += ticks;
            std::printf("[activity] seq=%llu screen=%u reasons=%u running=%u frames=%u power=%08lX\n",
                        static_cast<unsigned long long>(state.sequence), i, state.reasons, running[i], frames[i],
                        static_cast<unsigned long>(input.power));
        }
    };
    step(60);
    for (int replay = 0; replay < 2; ++replay)
    {
        input.visible = true;
        input.frame = s.targets[0].bounds;
        const auto before = frames[0];
        step(32 * 60);
        EXPECT_EQ(frames[0], before);
        EXPECT_EQ(frames[1], before + 1920U * static_cast<uint32_t>(replay + 1));
        input.visible = false;
        input.power = E_ACCESSDENIED;
        step(60);
        EXPECT_EQ(running[0] | running[1], 0U);
        input.power = S_OK;
        step(1);
        EXPECT_EQ(frames[0], before + 1);
        EXPECT_EQ(running[0] & running[1], kContinuousWork);
    }
    Monitor monitor;
    EXPECT_EQ(monitor.Subscriptions(), 0U);
    EXPECT_EQ(monitor.Start(nullptr, WM_APP, s), E_INVALIDARG);
    monitor.Stop();
    EXPECT_EQ(monitor.Subscriptions(), 0U);
}
} // namespace
