#include <gp/base/core/strings.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/ipc/shared_memory.h>
#include <gp/base/os/module.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/protocol.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/version.h>

#include "cli.h"
#include "event_loop.h"
#include "host_ipc.h"
#include "message_window.h"
#include "tray_icon.h"

#include <gtest/gtest.h>
#include <wil/resource.h>

#include <array>
#include <atomic>
#include <objbase.h>
#include <string>
#include <thread>
#include <vector>

namespace
{

using gp::apps::host::CliOptions;
using gp::apps::host::EvaluateSystemRequirement;
using gp::apps::host::HostCommandAction;
using gp::apps::host::HostEventLoop;
using gp::apps::host::HostMessageCommand;
using gp::apps::host::MapCliToForwardCommand;
using gp::apps::host::MessageWindow;
using gp::apps::host::MessageWindowCallbacks;
using gp::apps::host::ParseHostCommandLine;
using gp::apps::host::SendHostCommand;
using gp::apps::host::SystemCheckDecision;
using gp::apps::host::WaitEntry;
using gp::contracts::ids::kMinimumBuild;
using gp::contracts::ipc::HostCommand;
using gp::contracts::ipc::kSharedStateMagic;
using gp::contracts::ipc::kSharedStateVersion;
using gp::contracts::ipc::SharedStateV1;

std::wstring MakeUniqueToken()
{
    GUID guid = {};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    std::wstring formatted = gp::base::core::FormatGuid(guid);
    std::erase(formatted, L'{');
    std::erase(formatted, L'}');
    std::erase(formatted, L'-');
    return formatted;
}

TEST(DiagnosticsRequest, SkipsOfflineAndRequiresExactAcknowledgement)
{
    using gp::apps::host::DiagnosticRequest;
    const wchar_t* args[]{L"GlassPill.exe", L"/export-diagnostics"};
    EXPECT_EQ(HostMessageCommand::ExportDiagnostics, MapCliToForwardCommand(ParseHostCommandLine(2, args)));
    const auto name = L"Local\\GlassPill.Test." + MakeUniqueToken();
    const auto eventName = name + L".cmd";
    auto section =
        gp::base::ipc::SharedSection<SharedStateV1>::CreateOrOpen(name, kSharedStateMagic, kSharedStateVersion);
    auto event = gp::base::ipc::NamedEvent::Create(eventName);
    ASSERT_TRUE(section.Ok());
    ASSERT_TRUE(event.Ok());
    auto& state = *section.Value().Get();
    DiagnosticRequest offline;
    offline.Begin(name, eventName);
    EXPECT_EQ(S_FALSE, offline.Wait(0));
    EXPECT_EQ(0ULL, state.host.commandSeq);
    state.engine.status = gp::contracts::ipc::EngineStatus::Running;
    state.engine.enginePid = 123;
    state.host.hostPid = 456;
    state.host.conflictFlags = 3;
    state.engine.lastError = E_ACCESSDENIED;
    DiagnosticRequest request;
    request.Begin(name, eventName);
    ASSERT_EQ(HostCommand::DumpDiagnostics, state.host.command);
    EXPECT_EQ(456U, state.host.hostPid);
    EXPECT_EQ(3U, state.host.conflictFlags);
    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_TIMEOUT), request.Wait(0));
    state.engine.commandAckSeq = request.sequence;
    state.engine.lastError = S_OK;
    EXPECT_EQ(S_OK, request.Wait(0));
    EXPECT_EQ(E_ACCESSDENIED, request.engine.lastError);
    state.engine.commandAckSeq += 2;
    EXPECT_EQ(E_ABORT, request.Wait(0));
}

TEST(HostSystemCheckTest, EvaluatesBuildAndAutostartFlagIndependentlyOfHostOs)
{
    // 低于 Windows 11 22H2 (Build 22621)：普通模式弹窗退出，/autostart 模式静默退出
    for (const uint32_t unsupportedBuild : {0U, 19042U, 22000U, kMinimumBuild - 1U})
    {
        EXPECT_EQ(EvaluateSystemRequirement(unsupportedBuild, false), SystemCheckDecision::ShowErrorAndExit);
        EXPECT_EQ(EvaluateSystemRequirement(unsupportedBuild, true), SystemCheckDecision::SilentExit);
    }

    // 达到或超过 Build 22621：无论是否 /autostart 均继续运行
    for (const uint32_t supportedBuild : {kMinimumBuild, 22631U, 26100U, 26200U})
    {
        EXPECT_EQ(EvaluateSystemRequirement(supportedBuild, false), SystemCheckDecision::Continue);
        EXPECT_EQ(EvaluateSystemRequirement(supportedBuild, true), SystemCheckDecision::Continue);
    }
}

TEST(HostCliTest, ParsesAllSupportedFlagsAndIgnoresUnknownOnes)
{
    {
        const wchar_t* prepare[]{L"GlassPill.exe", L"/prepare-uninstall", L"/defer-cleanup"};
        const auto options = ParseHostCommandLine(3, prepare);
        EXPECT_EQ(options.action, HostCommandAction::PrepareUninstall);
        EXPECT_TRUE(options.deferCleanup);
        EXPECT_FALSE(options.purgeUserData);
        EXPECT_EQ(MapCliToForwardCommand(options), HostMessageCommand::None);
        const wchar_t* finish[]{L"GlassPill.exe", L"/finish-uninstall", L"/purge-user-data"};
        const auto cleanup = ParseHostCommandLine(3, finish);
        EXPECT_EQ(cleanup.action, HostCommandAction::FinishUninstall);
        EXPECT_TRUE(cleanup.purgeUserData);
    }
    {
        const std::array<const wchar_t*, 2U> argv = {L"GlassPill.exe", L"/prepare-upgrade"};
        const auto opts = ParseHostCommandLine(static_cast<int>(argv.size()), argv.data());
        EXPECT_EQ(opts.action, HostCommandAction::PrepareUpgrade);
        EXPECT_FALSE(opts.postInstall);
        EXPECT_EQ(MapCliToForwardCommand(opts), HostMessageCommand::None);
    }
    {
        const std::array<const wchar_t*, 2U> argv = {L"GlassPill.exe", L"/postupgrade"};
        const auto opts = ParseHostCommandLine(static_cast<int>(argv.size()), argv.data());
        EXPECT_TRUE(opts.postUpgrade);
        EXPECT_FALSE(opts.postInstall);
        EXPECT_EQ(MapCliToForwardCommand(opts), HostMessageCommand::None);
    }
    {
        const std::array<const wchar_t*, 1U> argv = {L"GlassPill.exe"};
        const CliOptions opts = ParseHostCommandLine(static_cast<int>(argv.size()), argv.data());
        EXPECT_EQ(opts.action, HostCommandAction::RunNormal);
        EXPECT_FALSE(opts.autostart);
        EXPECT_EQ(MapCliToForwardCommand(opts), HostMessageCommand::OpenSettings);
    }

    {
        const std::array<const wchar_t*, 2U> argv = {L"GlassPill.exe", L"/AUTOSTART"};
        const CliOptions opts = ParseHostCommandLine(static_cast<int>(argv.size()), argv.data());
        EXPECT_EQ(opts.action, HostCommandAction::RunNormal);
        EXPECT_TRUE(opts.autostart);
        EXPECT_FALSE(opts.postInstall);
        EXPECT_EQ(MapCliToForwardCommand(opts), HostMessageCommand::None);
    }

    {
        const std::array<const wchar_t*, 2U> argv = {L"GlassPill.exe", L"/postinstall"};
        const CliOptions opts = ParseHostCommandLine(static_cast<int>(argv.size()), argv.data());
        EXPECT_EQ(opts.action, HostCommandAction::RunNormal);
        EXPECT_FALSE(opts.autostart);
        EXPECT_TRUE(opts.postInstall);
        EXPECT_EQ(MapCliToForwardCommand(opts), HostMessageCommand::None);
    }

    {
        const std::array<const wchar_t*, 3U> argv = {L"GlassPill.exe", L"-register", L"/unknown"};
        const CliOptions opts = ParseHostCommandLine(static_cast<int>(argv.size()), argv.data());
        EXPECT_EQ(opts.action, HostCommandAction::Register);
        EXPECT_FALSE(opts.autostart);
    }

    {
        const std::array<const wchar_t*, 2U> argv = {L"GlassPill.exe", L"/unregister"};
        const CliOptions opts = ParseHostCommandLine(static_cast<int>(argv.size()), argv.data());
        EXPECT_EQ(opts.action, HostCommandAction::Unregister);
    }

    {
        const std::array<const wchar_t*, 2U> argv = {L"GlassPill.exe", L"/inject"};
        const CliOptions opts = ParseHostCommandLine(static_cast<int>(argv.size()), argv.data());
        EXPECT_EQ(opts.action, HostCommandAction::Inject);
        EXPECT_EQ(MapCliToForwardCommand(opts), HostMessageCommand::Inject);
    }

    {
        const std::array<const wchar_t*, 2U> argv = {L"GlassPill.exe", L"/quit"};
        const CliOptions opts = ParseHostCommandLine(static_cast<int>(argv.size()), argv.data());
        EXPECT_EQ(opts.action, HostCommandAction::Quit);
        EXPECT_EQ(MapCliToForwardCommand(opts), HostMessageCommand::Quit);
    }

    {
        const std::array<const wchar_t*, 3U> argv = {L"GlassPill.exe", L"/autostart", L"/safe"};
        const CliOptions opts = ParseHostCommandLine(static_cast<int>(argv.size()), argv.data());
        EXPECT_EQ(opts.action, HostCommandAction::EnterSafeMode);
        EXPECT_TRUE(opts.autostart);
        EXPECT_EQ(MapCliToForwardCommand(opts), HostMessageCommand::EnterSafeMode);
    }
}

TEST(HostIpcTest, SendHostCommandPublishesSeqLockCommandAndSignalsEvent)
{
    const std::wstring token = MakeUniqueToken();
    const std::wstring stateName = L"Local\\GlassPill.HostTest.State." + token;
    const std::wstring eventName = L"Local\\GlassPill.HostTest.Event." + token;

    auto stateRes =
        gp::base::ipc::SharedSection<SharedStateV1>::CreateOrOpen(stateName, kSharedStateMagic, kSharedStateVersion);
    ASSERT_TRUE(stateRes.Ok());
    auto eventRes = gp::base::ipc::NamedEvent::Create(eventName);
    ASSERT_TRUE(eventRes.Ok());

    ASSERT_EQ(SendHostCommand(HostCommand::StopAllFeatures, stateName, eventName), S_OK);
    EXPECT_EQ(eventRes.Value().Wait(1000U), gp::base::ipc::WaitResult::Signaled);
    EXPECT_EQ(stateRes.Value().Get()->host.hostPid, ::GetCurrentProcessId());
    EXPECT_EQ(stateRes.Value().Get()->host.command, HostCommand::StopAllFeatures);
    EXPECT_EQ(stateRes.Value().Get()->host.commandSeq, 2ULL);

    ASSERT_EQ(SendHostCommand(HostCommand::StartAllFeatures, stateName, eventName), S_OK);
    EXPECT_EQ(eventRes.Value().Wait(1000U), gp::base::ipc::WaitResult::Signaled);
    EXPECT_EQ(stateRes.Value().Get()->host.command, HostCommand::StartAllFeatures);
    EXPECT_EQ(stateRes.Value().Get()->host.commandSeq, 4ULL);
}

TEST(HostIpcTest, UnregisterWaitsForNewUnloadAcknowledgementAndToleratesAbsentEngine)
{
    using gp::apps::host::UnloadCurrentEngine;
    const std::wstring stateName = L"Local\\GlassPill.HostTest." + MakeUniqueToken();
    const auto eventName = stateName + L".Command";
    EXPECT_EQ(S_FALSE, UnloadCurrentEngine(stateName, eventName));
    auto mapping =
        gp::base::ipc::SharedSection<SharedStateV1>::CreateOrOpen(stateName, kSharedStateMagic, kSharedStateVersion);
    auto event = gp::base::ipc::NamedEvent::Create(eventName);
    ASSERT_TRUE(mapping.Ok());
    ASSERT_TRUE(event.Ok());
    auto& state = *mapping.Value().Get();
    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_TIMEOUT), UnloadCurrentEngine(stateName, eventName, 0));
    ASSERT_EQ(gp::base::ipc::WaitResult::Signaled, event.Value().Wait(0));
    state.engine.status = gp::contracts::ipc::EngineStatus::Running;
    std::jthread engine([&] {
        ASSERT_EQ(gp::base::ipc::WaitResult::Signaled, event.Value().Wait(3000));
        EXPECT_EQ(HostCommand::UnloadEngine, state.host.command);
        EXPECT_EQ(0U, state.host.hostPid);
        std::atomic_ref(state.engine.statusSeq).store(1);
        std::atomic_ref(state.engine.commandAckSeq).store(state.host.commandSeq);
        std::atomic_ref(state.engine.status).store(gp::contracts::ipc::EngineStatus::NotLoaded);
        std::atomic_ref(state.engine.statusSeq).store(2);
    });
    EXPECT_EQ(S_OK, UnloadCurrentEngine(stateName, eventName));
    engine.join();
    std::jthread failedRestore([&] {
        ASSERT_EQ(gp::base::ipc::WaitResult::Signaled, event.Value().Wait(3000));
        std::atomic_ref(state.engine.statusSeq).store(3);
        std::atomic_ref(state.engine.commandAckSeq).store(state.host.commandSeq);
        std::atomic_ref(state.engine.status).store(gp::contracts::ipc::EngineStatus::Faulted);
        std::atomic_ref(state.engine.lastError).store(RO_E_CLOSED);
        std::atomic_ref(state.engine.statusSeq).store(4);
    });
    EXPECT_EQ(RO_E_CLOSED, UnloadCurrentEngine(stateName, eventName));
}

TEST(HostIpcTest, MaintenanceWaitsForStopBeforeRequestingFinalUnload)
{
    using gp::apps::host::StopAndUnloadEngine;
    const std::wstring name = L"Local\\GlassPill.HostTest." + MakeUniqueToken();
    const auto command = name + L".Command";
    EXPECT_EQ(S_FALSE, StopAndUnloadEngine(name, command));
    auto mapping =
        gp::base::ipc::SharedSection<SharedStateV1>::CreateOrOpen(name, kSharedStateMagic, kSharedStateVersion);
    auto event = gp::base::ipc::NamedEvent::Create(command);
    ASSERT_TRUE(mapping.Ok());
    ASSERT_TRUE(event.Ok());
    auto& state = *mapping.Value().Get();
    std::jthread engine([&] {
        for (const auto expected : {HostCommand::StopAllFeatures, HostCommand::UnloadEngine})
        {
            ASSERT_EQ(gp::base::ipc::WaitResult::Signaled, event.Value().Wait(3000));
            EXPECT_EQ(expected, state.host.command);
            const auto seq = state.host.commandSeq;
            EXPECT_GT(seq, state.engine.commandAckSeq);
            EXPECT_EQ(gp::base::ipc::WaitResult::Timeout, event.Value().Wait(20));
            std::atomic_ref(state.engine.statusSeq).fetch_add(1);
            std::atomic_ref(state.engine.commandAckSeq).store(seq);
            std::atomic_ref(state.engine.status)
                .store(expected == HostCommand::UnloadEngine ? gp::contracts::ipc::EngineStatus::NotLoaded
                                                             : gp::contracts::ipc::EngineStatus::Running);
            std::atomic_ref(state.engine.statusSeq).fetch_add(1);
        }
    });
    EXPECT_EQ(S_OK, StopAndUnloadEngine(name, command));
}

TEST(HostIpcTest, UpgradeFallsBackToUnloadOnlyForUnknownCommand)
{
    using gp::contracts::ipc::EngineStatus;
    for (const bool legacy : {false, true})
    {
        const std::wstring name = L"Local\\GlassPill.HostTest." + MakeUniqueToken();
        const auto command = name + L".Command";
        auto mapping =
            gp::base::ipc::SharedSection<SharedStateV1>::CreateOrOpen(name, kSharedStateMagic, kSharedStateVersion);
        auto event = gp::base::ipc::NamedEvent::Create(command);
        ASSERT_TRUE(mapping.Ok());
        ASSERT_TRUE(event.Ok());
        auto& state = *mapping.Value().Get();
        std::jthread engine([&] {
            for (auto expected :
                 {HostCommand::StopAllFeatures, HostCommand::UnloadForUpgrade, HostCommand::UnloadEngine})
            {
                ASSERT_EQ(gp::base::ipc::WaitResult::Signaled, event.Value().Wait(3000));
                EXPECT_EQ(expected, state.host.command);
                const bool unknown = legacy && expected == HostCommand::UnloadForUpgrade;
                const bool done = !unknown && expected != HostCommand::StopAllFeatures;
                std::atomic_ref(state.engine.statusSeq).fetch_add(1);
                std::atomic_ref(state.engine.commandAckSeq).store(state.host.commandSeq);
                std::atomic_ref(state.engine.lastError).store(unknown ? E_INVALIDARG : S_OK);
                std::atomic_ref(state.engine.status).store(done ? EngineStatus::NotLoaded : EngineStatus::Running);
                std::atomic_ref(state.engine.statusSeq).fetch_add(1);
                if (done)
                {
                    break;
                }
            }
        });
        EXPECT_EQ(S_OK, gp::apps::host::StopAndUnloadEngine(name, command, 3000, true));
    }
}

TEST(HostIpcTest, PublishesLifetimeAndReadsOnlyStableEngineSnapshots)
{
    const auto token = MakeUniqueToken();
    const std::wstring stateName = L"Local\\GlassPill.HostTest.State." + token;
    const std::wstring statusName = L"Local\\GlassPill.HostTest.Status." + token;
    auto state =
        gp::base::ipc::SharedSection<SharedStateV1>::CreateOrOpen(stateName, kSharedStateMagic, kSharedStateVersion);
    ASSERT_TRUE(state.Ok());
    auto& host = state.Value().Get()->host;
    auto& engine = state.Value().Get()->engine;
    host.commandSeq = 5;
    {
        gp::apps::host::HostIpc ipc;
        ASSERT_EQ(ipc.Open(stateName, statusName), S_OK);
        EXPECT_EQ(host.hostPid, ::GetCurrentProcessId());
        EXPECT_EQ(host.hostVersion[0], static_cast<uint32_t>(GP_VERSION_MAJOR));
        EXPECT_EQ(host.hostVersion[1], static_cast<uint32_t>(GP_VERSION_MINOR));
        EXPECT_EQ(host.hostVersion[2], static_cast<uint32_t>(GP_VERSION_PATCH));
        EXPECT_EQ(host.hostVersion[3], static_cast<uint32_t>(GP_VERSION_BUILD));
        EXPECT_EQ(host.commandSeq, 6ULL);
        auto status = gp::base::ipc::NamedEvent::Open(statusName);
        ASSERT_TRUE(status.Ok());
        ASSERT_EQ(status.Value().Set(), S_OK);
        EXPECT_EQ(::WaitForSingleObject(ipc.StatusEvent(), 0), WAIT_OBJECT_0);
        EXPECT_EQ(::WaitForSingleObject(ipc.StatusEvent(), 0), WAIT_TIMEOUT);

        gp::contracts::ipc::EngineSection snapshot{};
        engine.enginePid = 17;
        engine.statusSeq = 1;
        EXPECT_FALSE(ipc.ReadEngine(snapshot));
        EXPECT_EQ(snapshot.enginePid, 0U);
        engine.status = gp::contracts::ipc::EngineStatus::Degraded;
        engine.featureCount = 100;
        engine.features[0] = {"sample", gp::contracts::ipc::FeatureStatus::Faulted, E_FAIL};
        engine.statusSeq = 2;
        ASSERT_TRUE(ipc.ReadEngine(snapshot));
        EXPECT_EQ(snapshot.enginePid, 17U);
        EXPECT_EQ(snapshot.statusSeq, 2ULL);
        EXPECT_EQ(snapshot.status, engine.status);
        EXPECT_EQ(snapshot.featureCount, gp::contracts::ipc::kMaxFeatureSlots);
        EXPECT_STREQ(snapshot.features[0].id, "sample");
        EXPECT_EQ(snapshot.features[0].status, gp::contracts::ipc::FeatureStatus::Faulted);
        ASSERT_EQ(SendHostCommand(HostCommand::ReloadSettings, stateName, statusName + L".Cmd"), S_OK);
        EXPECT_EQ(host.commandSeq, 8ULL);

        const uint32_t expectedConflicts =
            gp::contracts::ipc::kConflictStartAllBack | gp::contracts::ipc::kConflictTranslucentTB;
        ipc.PublishConflicts(expectedConflicts);
        EXPECT_EQ(host.conflictFlags, expectedConflicts);
        EXPECT_EQ(host.command, HostCommand::None);
        EXPECT_EQ(host.commandSeq, 10ULL);

        // 宿主发送新命令时必须保留既有的冲突软件标志位。
        ASSERT_EQ(SendHostCommand(HostCommand::StopAllFeatures, stateName, statusName + L".Cmd"), S_OK);
        EXPECT_EQ(host.conflictFlags, expectedConflicts);
        EXPECT_EQ(host.command, HostCommand::StopAllFeatures);
        EXPECT_EQ(host.commandSeq, 12ULL);
    }
    EXPECT_EQ(host.hostPid, 0U);
    EXPECT_EQ(host.commandSeq, 14ULL);
    EXPECT_EQ(host.command, HostCommand::None);
    EXPECT_EQ(host.conflictFlags, gp::contracts::ipc::kConflictNone);
    for (auto version : host.hostVersion)
    {
        EXPECT_EQ(version, 0U);
    }
    EXPECT_EQ(engine.enginePid, 17U);
    ASSERT_EQ(SendHostCommand(HostCommand::EnterSafeMode, stateName, statusName + L".Cmd", false), S_OK);
    EXPECT_EQ(host.hostPid, 0U);
    EXPECT_EQ(host.command, HostCommand::EnterSafeMode);
}

TEST(HostEventLoopTest, OneShotDeadlineSurvivesKernelWakeAndCanBeRearmed)
{
    HostEventLoop loop;
    wil::unique_handle event(::CreateEventW(nullptr, FALSE, TRUE, nullptr));
    ASSERT_TRUE(event.is_valid());
    bool signaled = false;
    loop.SetWaitEntries({{event.get(), [&] {
                              signaled = true;
                              loop.SetWaitEntries({});
                          }}});
    loop.SetDeadline(::GetTickCount64(), [&] {
        EXPECT_TRUE(signaled);
        loop.SetDeadline(::GetTickCount64(), [&] { loop.RequestQuit(33); });
    });
    EXPECT_EQ(loop.Run(), 33);
}

TEST(HostEventLoopTest, WakesUpOnSignaledKernelHandleWithoutPolling)
{
    wil::unique_handle wakeupEvent(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    ASSERT_TRUE(wakeupEvent.is_valid());

    HostEventLoop loop;
    bool callbackInvoked = false;
    WaitEntry entry;
    entry.handle = wakeupEvent.get();
    entry.onSignaled = [&] {
        callbackInvoked = true;
        ::ResetEvent(wakeupEvent.get());
        loop.RequestQuit(42);
    };
    std::vector<WaitEntry> entries;
    entries.push_back(std::move(entry));
    loop.SetWaitEntries(std::move(entries));

    ASSERT_NE(::SetEvent(wakeupEvent.get()), FALSE);
    EXPECT_EQ(loop.Run(), 42);
    EXPECT_TRUE(callbackInvoked);
}

TEST(HostTrayIconTest, PauseDoesNotHideSafetyOrConnectionStatus)
{
    gp::apps::host::TrayIcon tray;
    tray.SetTooltipKey("host.tooltip.running");
    EXPECT_EQ(tray.CurrentTooltipKey(), "host.tooltip.running");
    tray.SetEffectsPaused(true);
    EXPECT_EQ(tray.CurrentTooltipKey(), "host.tooltip.paused");
    tray.SetTooltipKey("host.tooltip.safe_mode");
    EXPECT_EQ(tray.CurrentTooltipKey(), "host.tooltip.safe_mode");
    tray.SetTooltipKey("host.tooltip.disconnected");
    EXPECT_EQ(tray.CurrentTooltipKey(), "host.tooltip.disconnected");
    tray.SetTooltipKey("host.tooltip.running");
    tray.OnTaskbarCreated();
    EXPECT_EQ(tray.CurrentTooltipKey(), "host.tooltip.paused");
    tray.SetEffectsPaused(false);
    EXPECT_EQ(tray.CurrentTooltipKey(), "host.tooltip.running");
}

TEST(HostMessageWindowTest, CreatesDualWindowsAndDispatchesCommandsAndThemeChanges)
{
    const HINSTANCE instance = gp::base::os::GetCurrentModule();
    ASSERT_NE(instance, nullptr);

    HostEventLoop loop;
    MessageWindow window;

    HostMessageCommand receivedCommand = HostMessageCommand::None;
    bool themeChanged = false;
    int displayChanges = 0;
    bool taskbarCreated = false;

    MessageWindowCallbacks callbacks;
    callbacks.onTaskbarCreated = [&] { taskbarCreated = true; };
    callbacks.onThemeChanged = [&] { themeChanged = true; };
    callbacks.onDisplaysChanged = [&] { ++displayChanges; };
    callbacks.onHostCommand = [&](HostMessageCommand cmd) {
        receivedCommand = cmd;
        if (cmd == HostMessageCommand::Quit)
        {
            loop.RequestQuit(7);
        }
    };

    ASSERT_EQ(window.Create(instance, std::move(callbacks)), S_OK);
    ASSERT_NE(window.MessageHwnd(), nullptr);
    ASSERT_NE(window.BroadcastHwnd(), nullptr);
    EXPECT_NE(window.MessageHwnd(), window.BroadcastHwnd());
    EXPECT_EQ(MessageWindow::FindExisting(), window.MessageHwnd());

    // 触发任务栏重建广播与主题切换通知
    ASSERT_NE(window.TaskbarCreatedMessageId(), 0U);
    ::SendMessageW(window.BroadcastHwnd(), window.TaskbarCreatedMessageId(), 0U, 0L);
    EXPECT_TRUE(taskbarCreated);

    ::SendMessageW(window.BroadcastHwnd(), WM_SETTINGCHANGE, 0U, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"));
    EXPECT_TRUE(themeChanged);
    const auto before = displayChanges;
    ::SendMessageW(window.BroadcastHwnd(), WM_DISPLAYCHANGE, 0, 0);
    ::SendMessageW(window.BroadcastHwnd(), WM_SETTINGCHANGE, SPI_SETWORKAREA, 0);
    EXPECT_EQ(displayChanges, before + 2);

    // 通过跨实例命令消息驱动退出主循环
    ASSERT_NE(window.HostCommandMessageId(), 0U);
    ASSERT_NE(::PostMessageW(window.MessageHwnd(), window.HostCommandMessageId(),
                             static_cast<WPARAM>(HostMessageCommand::Quit), 0L),
              FALSE);
    EXPECT_EQ(loop.Run(), 7);
    EXPECT_EQ(receivedCommand, HostMessageCommand::Quit);

    window.Destroy();
    EXPECT_EQ(window.MessageHwnd(), nullptr);
    EXPECT_EQ(window.BroadcastHwnd(), nullptr);
}

} // namespace
