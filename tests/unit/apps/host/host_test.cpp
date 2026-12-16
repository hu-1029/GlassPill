#include <gp/base/core/strings.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/ipc/shared_memory.h>
#include <gp/base/os/module.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/protocol.h>
#include <gp/contracts/ipc/shared_state.h>

#include "cli.h"
#include "event_loop.h"
#include "host_ipc.h"
#include "message_window.h"

#include <gtest/gtest.h>
#include <wil/resource.h>

#include <array>
#include <objbase.h>
#include <string>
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

TEST(HostMessageWindowTest, CreatesDualWindowsAndDispatchesCommandsAndThemeChanges)
{
    const HINSTANCE instance = gp::base::os::GetCurrentModule();
    ASSERT_NE(instance, nullptr);

    HostEventLoop loop;
    MessageWindow window;

    HostMessageCommand receivedCommand = HostMessageCommand::None;
    bool themeChanged = false;
    bool taskbarCreated = false;

    MessageWindowCallbacks callbacks;
    callbacks.onTaskbarCreated = [&] { taskbarCreated = true; };
    callbacks.onThemeChanged = [&] { themeChanged = true; };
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
