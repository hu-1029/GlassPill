#include <gp/contracts/ipc/activity.h>

#include <gtest/gtest.h>

namespace
{
using namespace gp::contracts::ipc;

TEST(ActivityContract, RejectsUnknownBitsWrongSourceInvalidLengthAndReplay)
{
    ActivityState state{};
    DisplayTarget target{};
    state.source[0] = target.source[0] = L'A';
    state.epoch = {11, 9};
    state.sequence = 2;
    const auto check = [&] { return ValidateActivity(state, target, state.epoch, 1); };
    EXPECT_EQ(check(), S_OK);
    EXPECT_EQ(ValidateActivity(state, target, state.epoch, 2), kDisplayStale);
    EXPECT_EQ(ValidateActivity(state, target, {12, 9}, 0), kDisplayStale);
    target.key = 1;
    EXPECT_EQ(check(), kDisplayStale);
    target.key = 0;
    target.source[0] = L'B';
    EXPECT_EQ(check(), kDisplayStale);
    target.source[0] = L'A';
    state.reasons = 0x80000000;
    state.blocked = kContinuousWork;
    EXPECT_EQ(check(), E_INVALIDARG);
    state.reasons = Manual;
    EXPECT_EQ(check(), S_OK);
    state.blocked = Sampling;
    EXPECT_EQ(check(), E_INVALIDARG);
    state.blocked = kContinuousWork;
    --state.length;
    EXPECT_EQ(check(), E_INVALIDARG);
    ++state.length;
    ++state.version;
    EXPECT_EQ(check(), HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
}

TEST(ActivityContract, ResumeOnlyConfirmedWorkAndForgetCancelledSources)
{
    ActivityGate gate;
    ActivityState state{};
    DisplayTarget target{};
    state.source[0] = target.source[0] = L'A';
    state.epoch = {1, 2};
    state.sequence = 1;
    state.reasons = Locked;
    state.blocked = kContinuousWork;
    const auto plan = [&](uint32_t running) { return gate.Plan(state, target, state.epoch, running); };
    ASSERT_EQ(plan(Sampling | Decoding | Presenting).Value().pause, Sampling | Decoding | Presenting);
    EXPECT_EQ(gate.Confirm(1, Redrawing), E_INVALIDARG);
    EXPECT_EQ(gate.Confirm(1, Sampling | Decoding), S_OK);
    gate.Cancel(Decoding);
    ++state.sequence;
    state.reasons |= Manual;
    EXPECT_EQ(plan(Presenting).Value().pause, Presenting);
    EXPECT_EQ(gate.Confirm(1, Presenting), kDisplayStale);
    gate.Cancel(Presenting);
    EXPECT_EQ(gate.Confirm(2, Presenting), E_INVALIDARG);
    state.reasons = state.blocked = 0;
    ++state.sequence;
    EXPECT_EQ(plan(0).Value().resume, Sampling);
    EXPECT_EQ(gate.Confirm(3, Sampling), S_OK);
    EXPECT_EQ(plan(0).Error(), kDisplayStale);
    ++state.sequence;
    EXPECT_EQ(plan(0).Value().resume, 0U);
    ++state.epoch.generation;
    ++state.sequence;
    EXPECT_EQ(plan(0).Error(), kDisplayStale);
}
} // namespace
