#include <gp/contracts/ipc/shared_state.h>

#include "engine_supervisor.h"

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
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, true, 14000));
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
        EXPECT_FALSE(supervisor.OnInjectionResult(kPid, false, kAttachGraceMs));
        EXPECT_EQ(supervisor.Phase(), AttachPhase::Retry);
        EXPECT_EQ(supervisor.OnTimeout(kAttachGraceMs + kRetryDelayMs, matches), FallbackAction::Inject);
        EXPECT_FALSE(supervisor.OnInjectionResult(kPid, false, 4000));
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
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, true, 7001));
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
        EXPECT_EQ(supervisor.OnInjectionResult(kPid, false, due), i == 2);
    }
    supervisor.OnTaskbarCreated(6000);
    EXPECT_EQ(supervisor.Phase(), AttachPhase::Stopped);
    EXPECT_FALSE(supervisor.Deadline());
    EXPECT_EQ(supervisor.OnTimeout(9000, true), FallbackAction::None);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid, false, 9000));
    supervisor.OnExplorerExited();
    supervisor.OnExplorerAppeared(kPid + 1);
    supervisor.OnTaskbarCreated(10000);
    EXPECT_EQ(supervisor.OnTimeout(13000, false), FallbackAction::Inject);
    EXPECT_FALSE(supervisor.OnInjectionResult(kPid + 1, false, 13000));
    EXPECT_EQ(supervisor.Phase(), AttachPhase::Retry);
}

} // namespace
