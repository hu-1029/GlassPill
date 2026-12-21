#include <gp/contracts/ipc/shared_state.h>

#include "engine_supervisor.h"
#include "event_loop.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>

namespace
{
using namespace gp::apps::host;
using namespace gp::contracts::ipc;

constexpr uint32_t kPid = 42U;

EngineSection Snapshot(EngineStatus status, uint32_t pid = kPid)
{
    EngineSection engine{};
    engine.enginePid = pid;
    engine.status = status;
    return engine;
}

TEST(EngineSupervisorTest, VisibleTrayWithoutEngineUsesFirstLoopTurn)
{
    EngineSupervisor supervisor;
    HostEventLoop loop;
    supervisor.OnExplorerAppeared(kPid);
    const auto start = ::GetTickCount64();
    supervisor.OnTaskbarCreated(start, true);
    ASSERT_TRUE(supervisor.Deadline());
    EXPECT_EQ(supervisor.Deadline(), start);
    LARGE_INTEGER begin{}, frequency{};
    ::QueryPerformanceFrequency(&frequency);
    ::QueryPerformanceCounter(&begin);
    loop.SetDeadline(*supervisor.Deadline(), [&] {
        const auto action = supervisor.OnTimeout(::GetTickCount64(), true, true);
        LARGE_INTEGER end{};
        ::QueryPerformanceCounter(&end);
        RecordProperty("fallback_us", std::to_string((end.QuadPart - begin.QuadPart) * 1000000 / frequency.QuadPart));
        EXPECT_EQ(action, FallbackAction::InjectAndWarnEarlyLoad);
        loop.RequestQuit(0);
    });
    EXPECT_EQ(loop.Run(), 0);
}

TEST(EngineSupervisorTest, TrayAddFollowsImmediateRequestEvenWhenTaskbarAlreadyExists)
{
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(100, true);
    EXPECT_TRUE(supervisor.ShouldDeferTrayIcon(100));
    ASSERT_EQ(supervisor.OnTimeout(101, false, true), FallbackAction::Inject);
    EXPECT_TRUE(supervisor.ShouldDeferTrayIcon(101));
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, S_OK, 110));
    EXPECT_FALSE(supervisor.ShouldDeferTrayIcon(110));
}

TEST(EngineSupervisorTest, TrayAddYieldsToBridgeOrBroadcastButNotToLongRetry)
{
    const auto missing = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    for (bool broadcast : {true, false})
    {
        EngineSupervisor supervisor;
        supervisor.OnExplorerAppeared(kPid);
        supervisor.OnTaskbarCreated(100, true);
        ASSERT_EQ(supervisor.OnTimeout(100, false, true), FallbackAction::Inject);
        EXPECT_FALSE(supervisor.OnInjectionResult(kPid, missing, 104));
        EXPECT_TRUE(supervisor.ShouldDeferTrayIcon(104));
        if (broadcast)
            supervisor.OnTaskbarCreated(500, true, true);
        else
            supervisor.OnTaskbarBridge(kPid, 500);
        EXPECT_TRUE(supervisor.ShouldDeferTrayIcon(500));
        ASSERT_EQ(supervisor.OnTimeout(500, false, true), FallbackAction::Inject);
        EXPECT_FALSE(supervisor.OnInjectionResult(kPid, missing, 510));
        EXPECT_FALSE(supervisor.ShouldDeferTrayIcon(510));
    }
}

TEST(EngineSupervisorTest, TrayAddIsReleasedWhenStartupIsInProgressOrRecovered)
{
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(100, true);
    EXPECT_EQ(supervisor.OnTimeout(101, true, false), FallbackAction::None);
    EXPECT_FALSE(supervisor.ShouldDeferTrayIcon(101));
    supervisor.OnEngineStatus(Snapshot(EngineStatus::SafeMode));
    EXPECT_FALSE(supervisor.ShouldDeferTrayIcon(102));
}

TEST(EngineSupervisorTest, PreviousExplorerPublicationDoesNotDelayNewDesktop)
{
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    auto previous = Snapshot(EngineStatus::Running);
    previous.statusSeq = 8;
    EXPECT_FALSE(supervisor.OnEngineStatus(previous).unpublishedForCurrentPid);
    supervisor.OnExplorerAppeared(kPid + 1);
    supervisor.OnTaskbarCreated(100, true);
    const auto changes = supervisor.OnEngineStatus(previous);
    EXPECT_FALSE(changes.statusChanged);
    EXPECT_EQ(supervisor.Status(), EngineStatus::NotLoaded);
    EXPECT_EQ(supervisor.OnTimeout(101, true, changes.unpublishedForCurrentPid),
              FallbackAction::InjectAndWarnEarlyLoad);
}

TEST(EngineSupervisorTest, CurrentOrAmbiguousPublicationCannotProveAbsence)
{
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    EngineSection sample{};
    EXPECT_TRUE(supervisor.OnEngineStatus(sample).unpublishedForCurrentPid);
    sample.statusSeq = 2;
    EXPECT_FALSE(supervisor.OnEngineStatus(sample).unpublishedForCurrentPid);
    sample.enginePid = kPid;
    EXPECT_FALSE(supervisor.OnEngineStatus(sample).unpublishedForCurrentPid);
    sample.enginePid = kPid + 1;
    sample.statusSeq = 3;
    EXPECT_FALSE(supervisor.OnEngineStatus(sample).unpublishedForCurrentPid);
    sample.statusSeq = 0;
    EXPECT_FALSE(supervisor.OnEngineStatus(sample).unpublishedForCurrentPid);
}

TEST(EngineSupervisorTest, BroadcastExpeditesNotFoundRetryOnlyOnce)
{
    const auto missing = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(100, true);
    ASSERT_EQ(supervisor.OnTimeout(101, true, true), FallbackAction::InjectAndWarnEarlyLoad);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, missing, 106));
    supervisor.OnTaskbarCreated(200, false);
    EXPECT_EQ(supervisor.Deadline(), 1106U);
    supervisor.OnTaskbarCreated(324, true, true);
    ASSERT_EQ(supervisor.OnTimeout(325, true, true), FallbackAction::Inject);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, missing, 526));
    supervisor.OnTaskbarCreated(528, true, true);
    EXPECT_EQ(supervisor.Deadline(), 1526U);
    EXPECT_EQ(supervisor.OnTimeout(1526, true), FallbackAction::Inject);
    EXPECT_TRUE(supervisor.OnInjectionResult(kPid, missing, 1530));
    EXPECT_FALSE(supervisor.Deadline());
}

TEST(EngineSupervisorTest, BridgeAdvancesOnlySecondAttemptAndKeepsBroadcastInReserve)
{
    const auto missing = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(100, true);
    ASSERT_EQ(supervisor.OnTimeout(100, true, true), FallbackAction::InjectAndWarnEarlyLoad);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, missing, 106));
    ASSERT_TRUE(supervisor.CanRetryOnBridge());
    supervisor.OnTaskbarBridge(kPid + 1, 150);
    EXPECT_EQ(supervisor.Deadline(), 1106U);
    supervisor.OnTaskbarBridge(kPid, 320);
    EXPECT_FALSE(supervisor.CanRetryOnBridge());
    EXPECT_EQ(supervisor.Deadline(), 320U);
    ASSERT_EQ(supervisor.OnTimeout(321, true, true), FallbackAction::Inject);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, missing, 330));
    supervisor.OnTaskbarBridge(kPid, 350);
    EXPECT_EQ(supervisor.Deadline(), 12330U);
    supervisor.OnTaskbarCreated(810, true, true);
    ASSERT_EQ(supervisor.OnTimeout(810, true, true), FallbackAction::Inject);
    EXPECT_TRUE(supervisor.OnInjectionResult(kPid, missing, 820));
}

TEST(EngineSupervisorTest, BridgeCannotOverrideUncertainStatusOrCancelBroadcastRetry)
{
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(100, true);
    ASSERT_EQ(supervisor.OnTimeout(100, false, true), FallbackAction::Inject);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, HRESULT_FROM_WIN32(ERROR_NOT_FOUND), 105));
    supervisor.OnTaskbarBridge(kPid, 300);
    EXPECT_EQ(supervisor.OnTimeout(300, false, false), FallbackAction::None);
    supervisor.OnTaskbarBridge(kPid, 320);
    EXPECT_EQ(supervisor.Deadline(), 1105U);
    supervisor.OnTaskbarCreated(780, true, true);
    EXPECT_EQ(supervisor.OnTimeout(780, false, true), FallbackAction::Inject);
}

TEST(EngineSupervisorTest, BridgeIsScopedToMissingEndpointAndCurrentExplorer)
{
    EngineSupervisor supervisor;
    for (auto pid : {kPid, kPid + 1})
    {
        supervisor.OnExplorerAppeared(pid);
        EXPECT_FALSE(supervisor.CanRetryOnBridge());
        supervisor.OnTaskbarCreated(100, true);
        ASSERT_EQ(supervisor.OnTimeout(100, false, true), FallbackAction::Inject);
        EXPECT_FALSE(supervisor.OnInjectionResult(pid, HRESULT_FROM_WIN32(ERROR_NOT_FOUND), 105));
        ASSERT_TRUE(supervisor.CanRetryOnBridge());
        supervisor.OnTaskbarBridge(pid, 200);
        supervisor.OnEngineStatus(Snapshot(EngineStatus::SafeMode, pid));
        EXPECT_FALSE(supervisor.CanRetryOnBridge());
        EXPECT_EQ(supervisor.OnTimeout(200, false, true), FallbackAction::None);
    }
    supervisor.OnExplorerAppeared(kPid + 2);
    supervisor.OnTaskbarCreated(400, true);
    ASSERT_EQ(supervisor.OnTimeout(400, false, true), FallbackAction::Inject);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid + 2, E_FAIL, 405));
    supervisor.OnTaskbarBridge(kPid + 2, 450);
    EXPECT_EQ(supervisor.Deadline(), 1405U);
}

TEST(EngineSupervisorTest, MissingEndpointReservesFinalAttemptForSlowTaskbar)
{
    const auto missing = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(100, true);
    ASSERT_EQ(supervisor.OnTimeout(101, true, true), FallbackAction::InjectAndWarnEarlyLoad);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, missing, 106));
    EXPECT_EQ(supervisor.OnTimeout(1105, true, true), FallbackAction::None);
    ASSERT_EQ(supervisor.OnTimeout(1106, true, true), FallbackAction::Inject);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, missing, 1108));
    EXPECT_EQ(supervisor.OnTimeout(10384, true, true), FallbackAction::None);
    supervisor.OnTaskbarCreated(10384, true);
    EXPECT_EQ(supervisor.Deadline(), 13108U);
    supervisor.OnTaskbarCreated(10385, true, true);
    EXPECT_EQ(supervisor.OnTimeout(10386, true, true), FallbackAction::Inject);
    EXPECT_TRUE(supervisor.OnInjectionResult(kPid, missing, 10388));
    supervisor.OnTaskbarCreated(10400, true);
    EXPECT_EQ(supervisor.Phase(), AttachPhase::Stopped);
    EXPECT_FALSE(supervisor.Deadline());
}

TEST(EngineSupervisorTest, MissingBroadcastHasFiniteDeadlineAndRecoveryCancelsIt)
{
    for (bool recovered : {true, false})
    {
        EngineSupervisor supervisor;
        supervisor.OnExplorerAppeared(kPid);
        supervisor.OnTaskbarCreated(100, true);
        for (const auto now : {100U, 1100U})
        {
            ASSERT_EQ(supervisor.OnTimeout(now, false, true), FallbackAction::Inject);
            EXPECT_FALSE(supervisor.OnInjectionResult(kPid, HRESULT_FROM_WIN32(ERROR_NOT_FOUND), now));
        }
        EXPECT_EQ(supervisor.Deadline(), 13100U);
        if (recovered)
        {
            supervisor.OnEngineStatus(Snapshot(EngineStatus::Running));
        }
        EXPECT_EQ(supervisor.OnTimeout(13100, false, true), recovered ? FallbackAction::None : FallbackAction::Inject);
    }
}

TEST(EngineSupervisorTest, MixedFailuresDoNotExtendTheLastRetry)
{
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(100, true);
    ASSERT_EQ(supervisor.OnTimeout(100, false, true), FallbackAction::Inject);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, E_FAIL, 100));
    ASSERT_EQ(supervisor.OnTimeout(1100, false, true), FallbackAction::Inject);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, HRESULT_FROM_WIN32(ERROR_NOT_FOUND), 1100));
    EXPECT_EQ(supervisor.Deadline(), 2100U);
}

TEST(EngineSupervisorTest, EarlyRetryRequiresFreshAbsenceAndRespectsRecovery)
{
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(100, true);
    ASSERT_EQ(supervisor.OnTimeout(101, false, true), FallbackAction::Inject);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, HRESULT_FROM_WIN32(ERROR_NOT_FOUND), 106));
    supervisor.OnTaskbarCreated(524, true, true);
    EXPECT_EQ(supervisor.OnTimeout(525, false, false), FallbackAction::None);
    EXPECT_EQ(supervisor.Deadline(), 1106U);
    supervisor.OnEngineStatus(Snapshot(EngineStatus::SafeMode));
    EXPECT_FALSE(supervisor.Deadline());
    EXPECT_EQ(supervisor.OnTimeout(1106, false, true), FallbackAction::None);
}

TEST(EngineSupervisorTest, FirstVisibleBroadcastCanFollowHiddenStartupSnapshot)
{
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(100, false);
    EXPECT_EQ(supervisor.Deadline(), 3100U);
    supervisor.OnTaskbarCreated(400, true);
    EXPECT_EQ(supervisor.Deadline(), 400U);
    EXPECT_EQ(supervisor.OnTimeout(400, true, false), FallbackAction::None);
    supervisor.OnTaskbarCreated(500, true);
    EXPECT_EQ(supervisor.Deadline(), 3100U);
    supervisor.OnExplorerAppeared(kPid + 1);
    supervisor.OnTaskbarCreated(600, true);
    EXPECT_EQ(supervisor.OnTimeout(600, true, true), FallbackAction::InjectAndWarnEarlyLoad);
}

TEST(EngineSupervisorTest, VisibleTrayKeepsOriginalGraceWhenStartupIsUncertain)
{
    for (auto status : {EngineStatus::NotLoaded, EngineStatus::Starting, EngineStatus::Stopping, EngineStatus::Faulted})
    {
        EngineSupervisor supervisor;
        supervisor.OnExplorerAppeared(kPid);
        supervisor.OnTaskbarCreated(100, true);
        supervisor.OnEngineStatus(Snapshot(status));
        EXPECT_EQ(supervisor.OnTimeout(105, true, status != EngineStatus::NotLoaded), FallbackAction::None);
        supervisor.OnTaskbarCreated(500, true);
        EXPECT_EQ(supervisor.Deadline(), 3100U);
        EXPECT_EQ(supervisor.OnTimeout(3099, true, true), FallbackAction::None);
        EXPECT_EQ(supervisor.OnTimeout(3100, true), FallbackAction::InjectAndWarnEarlyLoad);
    }
}

TEST(EngineSupervisorTest, StatusArrivingBeforeImmediateCheckCancelsFallback)
{
    for (auto status : {EngineStatus::Running, EngineStatus::Degraded, EngineStatus::SafeMode})
    {
        EngineSupervisor supervisor;
        supervisor.OnExplorerAppeared(kPid);
        supervisor.OnTaskbarCreated(100, true);
        supervisor.OnEngineStatus(Snapshot(status));
        EXPECT_FALSE(supervisor.Deadline());
        EXPECT_EQ(supervisor.OnTimeout(100, true, true), FallbackAction::None);
    }
}

TEST(EngineSupervisorTest, ImmediateCheckCannotBypassRetryOrCarryOverToNextExplorer)
{
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(100, true);
    EXPECT_EQ(supervisor.OnTimeout(100, false, true), FallbackAction::Inject);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, E_FAIL, 101));
    supervisor.OnTaskbarCreated(102, true);
    EXPECT_EQ(supervisor.OnTimeout(102, true, true), FallbackAction::None);
    EXPECT_EQ(supervisor.OnTimeout(1101, true, true), FallbackAction::Inject);
    supervisor.OnExplorerAppeared(kPid + 1);
    supervisor.OnTaskbarCreated(1200, false);
    EXPECT_EQ(supervisor.OnTimeout(1200, true, true), FallbackAction::None);
    EXPECT_EQ(supervisor.Deadline(), 4200U);
}

TEST(EngineSupervisorTest, WaitsForTaskbarAndUsesOneAbsoluteDeadline)
{
    EngineSupervisor supervisor;
    EXPECT_EQ(supervisor.Phase(), AttachPhase::WaitingExplorer);
    supervisor.OnTaskbarCreated(0);
    EXPECT_FALSE(supervisor.Deadline());
    supervisor.OnExplorerAppeared(kPid);
    EXPECT_EQ(supervisor.Phase(), AttachPhase::WaitingTaskbar);
    EXPECT_EQ(supervisor.OnTimeout(9000, false), FallbackAction::None);
    supervisor.OnTaskbarCreated(10000);
    EXPECT_EQ(supervisor.Phase(), AttachPhase::Grace);
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(11000);
    EXPECT_EQ(supervisor.Deadline(), 13000U);
    EXPECT_EQ(supervisor.OnTimeout(12999, false), FallbackAction::None);
    EXPECT_EQ(supervisor.OnTimeout(13000, false), FallbackAction::Inject);
    EXPECT_EQ(supervisor.Phase(), AttachPhase::Injecting);
    EXPECT_FALSE(supervisor.Deadline());
    EXPECT_EQ(supervisor.OnTimeout(14000, false), FallbackAction::None);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, S_OK, 14000));
    EXPECT_EQ(supervisor.Status(), EngineStatus::NotLoaded);
    EXPECT_EQ(supervisor.Phase(), AttachPhase::Observing);
    EXPECT_TRUE(supervisor.OnEngineStatus(Snapshot(EngineStatus::Running)).statusChanged);
    EXPECT_FALSE(supervisor.Deadline());
}

TEST(EngineSupervisorTest, EarlyLoadBeforeOrDuringGraceCancelsFallback)
{
    for (auto status : {EngineStatus::Running, EngineStatus::Degraded})
    {
        for (bool beforeBroadcast : {false, true})
        {
            EngineSupervisor supervisor;
            supervisor.OnExplorerAppeared(kPid);
            if (!beforeBroadcast)
            {
                supervisor.OnTaskbarCreated(0);
                supervisor.OnEngineStatus(Snapshot(EngineStatus::Starting));
                EXPECT_EQ(supervisor.Deadline(), kAttachGraceMs);
            }
            EXPECT_TRUE(supervisor.OnEngineStatus(Snapshot(status)).statusChanged);
            EXPECT_FALSE(supervisor.OnEngineStatus(Snapshot(status)).statusChanged);
            supervisor.OnTaskbarCreated(100);
            EXPECT_EQ(supervisor.Phase(), AttachPhase::Observing);
            EXPECT_FALSE(supervisor.Deadline());
            EXPECT_EQ(supervisor.OnTimeout(5000, true), FallbackAction::None);
        }
    }
}

TEST(EngineSupervisorTest, WarnsOnlyForMatchingEarlyRegistrationAndOnlyOnce)
{
    for (bool matches : {false, true})
    {
        EngineSupervisor supervisor;
        supervisor.OnExplorerAppeared(kPid);
        supervisor.OnTaskbarCreated(0);
        supervisor.OnEngineStatus(Snapshot(EngineStatus::Starting));
        EXPECT_EQ(supervisor.OnTimeout(kAttachGraceMs, matches),
                  matches ? FallbackAction::InjectAndWarnEarlyLoad : FallbackAction::Inject);
        EXPECT_FALSE(supervisor.OnInjectionResult(kPid, E_FAIL, kAttachGraceMs));
        EXPECT_EQ(supervisor.Phase(), AttachPhase::Retry);
        EXPECT_EQ(supervisor.OnTimeout(kAttachGraceMs + kRetryDelayMs, matches), FallbackAction::Inject);
        EXPECT_FALSE(supervisor.OnInjectionResult(kPid, E_FAIL, 4000));
        supervisor.OnEngineStatus(Snapshot(EngineStatus::Running));
        EXPECT_EQ(supervisor.OnTimeout(5000, matches), FallbackAction::None);
        EXPECT_FALSE(supervisor.Deadline());
    }
}

TEST(EngineSupervisorTest, RestartDiscardsOldSnapshotTimeoutAndResult)
{
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(0);
    supervisor.OnExplorerExited();
    EXPECT_EQ(supervisor.ExplorerPid(), 0U);
    EXPECT_EQ(supervisor.Phase(), AttachPhase::WaitingExplorer);
    EXPECT_EQ(supervisor.OnTimeout(3000, true), FallbackAction::None);
    EXPECT_FALSE(supervisor.OnEngineStatus(Snapshot(EngineStatus::Running)).statusChanged);

    supervisor.OnExplorerAppeared(kPid + 1);
    supervisor.OnTaskbarCreated(4000);
    EXPECT_FALSE(supervisor.OnEngineStatus(Snapshot(EngineStatus::SafeMode)).safeMode);
    EXPECT_EQ(supervisor.OnTimeout(7000, false), FallbackAction::Inject);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, S_OK, 7001));
    EXPECT_EQ(supervisor.Phase(), AttachPhase::Injecting);
    // 新广播也可能先于旧句柄的退出通知。
    supervisor.OnExplorerAppeared(kPid + 2);
    supervisor.OnTaskbarCreated(8000);
    supervisor.OnEngineStatus(Snapshot(EngineStatus::Running, kPid + 2));
    EXPECT_EQ(supervisor.Phase(), AttachPhase::Observing);
    EXPECT_FALSE(supervisor.Deadline());
}

TEST(EngineSupervisorTest, SafeModeReportsReasonOncePerEntryAndStopsRetries)
{
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(10);
    auto engine = Snapshot(EngineStatus::SafeMode);
    engine.safeModeReason = SafeModeReason::CrashLoop;
    EXPECT_EQ(supervisor.OnEngineStatus(engine).safeMode, SafeModeReason::CrashLoop);
    EXPECT_FALSE(supervisor.OnEngineStatus(engine).safeMode);
    supervisor.OnTaskbarCreated(20);
    EXPECT_FALSE(supervisor.Deadline());
    EXPECT_EQ(supervisor.OnTimeout(4000, true), FallbackAction::None);
    supervisor.OnEngineStatus(Snapshot(EngineStatus::Running));
    engine.safeModeReason = SafeModeReason::HostCommanded;
    EXPECT_EQ(supervisor.OnEngineStatus(engine).safeMode, SafeModeReason::HostCommanded);
}

TEST(EngineSupervisorTest, FaultsAreDeduplicatedByIdAcrossSlotsAndExplorerRestarts)
{
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    auto engine = Snapshot(EngineStatus::Degraded);
    engine.featureCount = 2;
    engine.features[0] = {"alpha", FeatureStatus::Faulted, E_FAIL};
    engine.features[1] = {"alpha", FeatureStatus::Faulted, E_FAIL};
    EXPECT_EQ(supervisor.OnEngineStatus(engine).faulted, std::vector<std::string>{"alpha"});
    engine.features[0].status = FeatureStatus::Running;
    engine.features[1] = {"beta", FeatureStatus::Faulted, E_FAIL};
    EXPECT_EQ(supervisor.OnEngineStatus(engine).faulted, std::vector<std::string>{"beta"});
    supervisor.OnExplorerExited();
    supervisor.OnExplorerAppeared(++engine.enginePid);
    engine.features[0].status = FeatureStatus::Faulted;
    EXPECT_TRUE(supervisor.OnEngineStatus(engine).faulted.empty());

    engine.featureCount = 1000;
    auto& id = engine.features[0].id;
    std::fill(std::begin(id), std::end(id), 'x');
    EXPECT_EQ(supervisor.OnEngineStatus(engine).faulted,
              std::vector<std::string>{std::string(kFeatureIdCapacity, 'x')});
}

TEST(EngineSupervisorTest, ThirdConsecutiveFailureStopsUntilRecoveryOrNewExplorer)
{
    EngineSupervisor supervisor;
    supervisor.OnExplorerAppeared(kPid);
    supervisor.OnTaskbarCreated(0);
    for (uint64_t i = 0; i < 3; ++i)
    {
        const auto due = kAttachGraceMs + i * kRetryDelayMs;
        EXPECT_EQ(supervisor.Deadline(), due);
        EXPECT_EQ(supervisor.OnTimeout(due - 1, false), FallbackAction::None);
        ASSERT_EQ(supervisor.OnTimeout(due, false), FallbackAction::Inject);
        EXPECT_EQ(supervisor.OnInjectionResult(kPid, E_FAIL, due), i == 2);
    }
    supervisor.OnTaskbarCreated(6000);
    EXPECT_EQ(supervisor.Phase(), AttachPhase::Stopped);
    EXPECT_FALSE(supervisor.Deadline());
    EXPECT_EQ(supervisor.OnTimeout(9000, true), FallbackAction::None);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, E_FAIL, 9000));
    supervisor.OnExplorerExited();
    supervisor.OnExplorerAppeared(kPid + 1);
    supervisor.OnTaskbarCreated(10000);
    EXPECT_EQ(supervisor.OnTimeout(13000, false), FallbackAction::Inject);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid + 1, E_FAIL, 13000));
    EXPECT_EQ(supervisor.Phase(), AttachPhase::Retry);
}

} // namespace
