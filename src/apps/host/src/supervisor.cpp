#include "supervisor.h"

#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/base/os/paths.h>
#include <gp/base/os/process.h>
#include <gp/contracts/ids/ids.h>
#include <gp/services/injector/injector.h>
#include <gp/services/registration/lifecycle.h>
#include <gp/services/registration/registration.h>

#include "conflict_detector.h"
#include "event_loop.h"
#include "host_text.h"
#include "tray_icon.h"

#include <dwmapi.h>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gp::apps::host
{
namespace
{
using contracts::ipc::EngineStatus;
using contracts::ipc::SafeModeReason;

// OUTOFCONTEXT 在安装它的主线程回调。只唤醒事件循环，避免在窗口事件中重入监护逻辑。
thread_local HANDLE g_trayShown = nullptr;
constexpr wchar_t kTaskbarBridge[] = L"Windows.UI.Composition.DesktopWindowContentBridge";

void CALLBACK OnTrayEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG object, LONG child, DWORD, DWORD) noexcept
{
    if (!g_trayShown || !hwnd || object != OBJID_WINDOW || child != CHILDID_SELF)
    {
        return;
    }
    wchar_t name[64]{};
    const auto* expected = event == EVENT_OBJECT_CREATE ? kTaskbarBridge : L"Shell_TrayWnd";
    if (::GetClassNameW(hwnd, name, 64) && std::wstring_view(name) == expected)
    {
        ::SetEvent(g_trayShown);
    }
}

bool HasTaskbarBridge(DWORD pid) noexcept
{
    const HWND tray = ::FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!pid || !tray || base::os::GetWindowProcessId(tray) != pid)
    {
        return false;
    }
    const HWND bridge = ::FindWindowExW(tray, nullptr, kTaskbarBridge, nullptr);
    return bridge && base::os::GetWindowProcessId(bridge) == pid;
}

bool TrayVisible(DWORD pid) noexcept
{
    const HWND tray = ::FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD cloaked = 0;
    return pid && tray && base::os::GetWindowProcessId(tray) == pid && ::IsWindowVisible(tray) &&
           SUCCEEDED(::DwmGetWindowAttribute(tray, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && !cloaked;
}

bool InstanceAbsent(DWORD pid)
{
    // Runtime 在首次发布状态前就持有实例互斥体。只查存在性，不创建、不抢占，拒绝访问也保留宽限期。
    const auto name = std::format(contracts::ids::kEngineInstanceMutexFormat, pid);
    wil::unique_handle instance(::OpenMutexW(SYNCHRONIZE, FALSE, name.c_str()));
    return !instance && ::GetLastError() == ERROR_FILE_NOT_FOUND;
}

std::string_view TooltipKey(EngineStatus status) noexcept
{
    switch (status)
    {
    case EngineStatus::NotLoaded:
        return "host.tooltip.not_loaded";
    case EngineStatus::Starting:
        return "host.tooltip.starting";
    case EngineStatus::Running:
        return "host.tooltip.running";
    case EngineStatus::Degraded:
        return "host.tooltip.degraded";
    case EngineStatus::SafeMode:
        return "host.tooltip.safe_mode";
    case EngineStatus::Stopping:
        return "host.tooltip.stopping";
    case EngineStatus::Faulted:
        return "host.tooltip.faulted";
    default:
        return "host.tooltip.unknown";
    }
}

std::wstring SafeModeMessage(SafeModeReason reason)
{
    std::wstring text;
    switch (reason)
    {
    case SafeModeReason::CrashLoop:
        text = base::i18n::GetString("host.warning.safe_mode_crash_loop");
        break;
    case SafeModeReason::ShiftKey:
        text = base::i18n::GetString("host.warning.safe_mode_shift_key");
        break;
    case SafeModeReason::UserForced:
        text = base::i18n::GetString("host.warning.safe_mode_user_forced");
        break;
    case SafeModeReason::HostCommanded:
        text = base::i18n::GetString("host.warning.safe_mode_host_commanded");
        break;
    case SafeModeReason::UnsupportedBuild:
        text = base::i18n::GetString("host.warning.safe_mode_unsupported_build");
        break;
    default:
        text = base::i18n::GetString("host.warning.safe_mode_unknown");
        break;
    }
    return text + L"\n" + base::i18n::GetString("host.warning.safe_mode_recovery_hint");
}

bool RegistrationMatches(std::wstring_view path) noexcept
{
    const auto result = services::registration::QueryRegistration(path);
    if (!result)
    {
        GP_LOG_WARN("host", "registration query failed: 0x{:08X}", static_cast<DWORD>(result.Error()));
        return false;
    }
    const auto& status = result.Value();
    return status.comRegistered && status.ssoRegistered && status.pathMatches;
}
} // namespace

Supervisor::Supervisor(HostEventLoop& loop, TrayIcon& tray) noexcept : m_loop(loop), m_tray(tray) {}

Supervisor::~Supervisor() noexcept
{
    StopWatchingTray();
    m_loop.SetDeadline(0, {});
    m_loop.SetWaitEntries({});
}

void Supervisor::WatchTrayShow() noexcept
{
    if (m_showHook || !m_trayShown)
    {
        return;
    }
    // 仅在等待任务栏期间订阅。安装失败仍有 TaskbarCreated 广播。
    m_showHook.reset(::SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, OnTrayEvent, 0, 0,
                                       WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS));
    if (m_showHook)
    {
        g_trayShown = m_trayShown.get();
    }
}

void Supervisor::WatchTaskbarBridge(DWORD pid) noexcept
{
    // 主任务栏已显示，复用原唤醒事件。只监听本次 Explorer，订阅后再补查调用期间新建的子窗口。
    StopWatchingTray();
    if (!m_trayShown)
    {
        return;
    }
    m_bridgeHook.reset(::SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_CREATE, nullptr, OnTrayEvent, pid, 0,
                                         WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS));
    if (m_bridgeHook)
    {
        g_trayShown = m_trayShown.get();
    }
    else
    {
        GP_LOG_WARN("boot", "pid={} bridge watch failed: {}", pid, ::GetLastError());
    }
    CheckTaskbarBridge();
}

void Supervisor::CheckTaskbarBridge()
{
    const auto pid = m_engine.ExplorerPid();
    if (!m_engine.CanRetryOnBridge() || !HasTaskbarBridge(pid))
    {
        return;
    }
    LARGE_INTEGER observed{};
    ::QueryPerformanceCounter(&observed);
    m_engine.OnTaskbarBridge(pid, ::GetTickCount64());
    GP_LOG_INFO("boot", "host={} pid={} event=HostBridge qpc={}", ::GetCurrentProcessId(), pid, observed.QuadPart);
}

void Supervisor::StopWatchingTray() noexcept
{
    g_trayShown = nullptr;
    m_showHook.reset();
    m_bridgeHook.reset();
}

HRESULT Supervisor::Start() noexcept
try
{
    const auto hr = m_ipc.Open();
    if (FAILED(hr))
    {
        return hr;
    }
    m_trayShown.reset(::CreateEventW(nullptr, FALSE, FALSE, nullptr));
    WatchTrayShow();
    // 先订阅再快照，覆盖任务栏已出现或刚好在启动时显示的情况。
    if (::FindWindowW(L"Shell_TrayWnd", nullptr))
    {
        OnTaskbarCreated();
    }
    else
    {
        WatchExplorer();
    }
    if (!m_conflictScannedOnce)
    {
        ScanConflicts(0U);
    }
    return S_OK;
}
catch (...)
{
    return E_OUTOFMEMORY;
}

void Supervisor::OnTaskbarCreated(bool broadcast)
{
    if (!m_ipc.StatusEvent())
    {
        m_tray.FlushPendingIcon();
        return;
    }
    // 广播可能先于旧进程句柄的唤醒被处理，必须重新确认归属。
    WatchExplorer();
    const auto pid = m_engine.ExplorerPid();
    const bool visible = TrayVisible(pid);
    if (visible)
    {
        StopWatchingTray();
    }
    LARGE_INTEGER observed{};
    ::QueryPerformanceCounter(&observed);
    m_engine.OnTaskbarCreated(::GetTickCount64(), visible, broadcast);
    ReadStatus();
    GP_LOG_INFO("boot", "host={} pid={} event=HostTray qpc={} visible={} status={} broadcast={}",
                ::GetCurrentProcessId(), pid, observed.QuadPart, visible, static_cast<uint32_t>(m_engine.Status()),
                broadcast);
    ArmDeadline();
}

void Supervisor::WatchExplorer()
{
    const auto pid = services::injector::FindShellExplorerPid();
    if (pid && (!m_process || pid.Value() != m_engine.ExplorerPid()))
    {
        // 暂停只对原引擎实例有效，TaskbarCreated 可能先于旧进程退出通知到达。
        m_tray.SetEffectsPaused(false);
        wil::unique_handle process(::OpenProcess(SYNCHRONIZE, FALSE, pid.Value()));
        if (!process)
        {
            GP_LOG_WARN("host", "cannot watch explorer pid={}: {}", pid.Value(), ::GetLastError());
        }
        m_process = std::move(process);
        if (!m_process)
        {
            m_engine.OnExplorerExited();
        }
        else
        {
            m_engine.OnExplorerAppeared(pid.Value());
            GP_LOG_INFO("host", "watching explorer pid={}", pid.Value());
            ScanConflicts(pid.Value());
        }
    }
    UpdateWaitEntries();
    if (m_engine.Phase() != AttachPhase::Stopped)
    {
        m_tray.SetTooltipKey(m_process ? TooltipKey(m_engine.Status()) : "host.tooltip.waiting_explorer",
                             m_process && m_engine.Status() == EngineStatus::SafeMode);
    }
}

void Supervisor::UpdateWaitEntries()
{
    const auto onStatus = [this] {
        if (!m_process)
        {
            WatchExplorer();
        }
        ReadStatus();
        ArmDeadline();
    };
    const auto onTrayShown = [this] {
        if (m_bridgeHook)
        {
            CheckTaskbarBridge();
            ArmDeadline();
        }
        else if (m_showHook)
        {
            OnTaskbarCreated();
        }
    };
    m_loop.SetWaitEntries({{m_process.get(), [this] { OnExplorerExited(); }},
                           {m_ipc.StatusEvent(), onStatus},
                           {m_trayShown.get(), onTrayShown}});
}

void Supervisor::OnExplorerExited()
{
    const auto oldPid = m_engine.ExplorerPid();
    GP_LOG_INFO("host", "explorer exited: pid={}", oldPid);
    m_tray.SetEffectsPaused(false);
    m_engine.OnExplorerExited();
    m_process.reset();
    m_loop.SetDeadline(0, {});
    StopWatchingTray();
    WatchTrayShow();
    UpdateWaitEntries();
    m_tray.SetTooltipKey("host.tooltip.waiting_restart");
    // 新窗口可能早于旧句柄的退出信号出现。
    const HWND tray = ::FindWindowW(L"Shell_TrayWnd", nullptr);
    if (tray && base::os::GetWindowProcessId(tray) != oldPid)
    {
        OnTaskbarCreated();
    }
}

bool Supervisor::ReadStatus()
{
    // 引擎可在任务栏之前上报安全模式。托盘就绪后再消费首次快照，以免提前用掉一次性通知。
    if (m_engine.Phase() == AttachPhase::WaitingTaskbar)
    {
        return false;
    }
    contracts::ipc::EngineSection snapshot{};
    if (!m_engine.ExplorerPid() || !m_ipc.ReadEngine(snapshot))
    {
        return false;
    }
    const auto changes = m_engine.OnEngineStatus(snapshot);
    if (changes.unpublishedForCurrentPid && snapshot.enginePid && m_engine.Phase() == AttachPhase::Grace)
    {
        GP_LOG_INFO("boot", "pid={} previous engine pid={} seq={}", m_engine.ExplorerPid(), snapshot.enginePid,
                    snapshot.statusSeq);
    }
    if (changes.statusChanged)
    {
        m_tray.SetTooltipKey(TooltipKey(m_engine.Status()), m_engine.Status() == EngineStatus::SafeMode);
    }
    if (changes.safeMode)
    {
        m_tray.SetEffectsPaused(false);
        m_tray.ShowWarning(base::i18n::GetString("host.warning.safe_mode_title"), SafeModeMessage(*changes.safeMode));
    }
    for (const auto& id : changes.faulted)
    {
        m_tray.ShowWarning(
            base::i18n::GetString("host.warning.feature_faulted_title"),
            FormatHostText("host.warning.feature_faulted_body", L"{feature}", base::core::Utf8ToWide(id)));
    }
    return changes.unpublishedForCurrentPid;
}

void Supervisor::ArmDeadline()
{
    if (m_bridgeHook && !m_engine.CanRetryOnBridge())
    {
        StopWatchingTray();
    }
    if (const auto deadline = m_engine.Deadline())
    {
        m_loop.SetDeadline(*deadline, [this] { OnTimeout(); });
    }
    else
    {
        m_loop.SetDeadline(0, {});
    }
    if (!m_engine.ShouldDeferTrayIcon(::GetTickCount64()))
    {
        m_tray.FlushPendingIcon();
    }
}

void Supervisor::OnTimeout()
{
    // 超时与状态事件可能同时就绪。使用最新快照，并只对仍受监护的同一桌面执行操作。
    const bool unpublished = ReadStatus();
    if (!m_engine.Deadline())
    {
        ArmDeadline();
        return;
    }
    const auto pid = m_engine.ExplorerPid();
    const auto current = services::injector::FindShellExplorerPid();
    if (!current || current.Value() != pid || ::WaitForSingleObject(m_process.get(), 0) != WAIT_TIMEOUT)
    {
        OnExplorerExited();
        return;
    }
    const auto dir = base::os::GetModuleDirectory(nullptr);
    services::injector::InjectOptions options;
    if (dir)
    {
        options.loaderPath = services::registration::ResolveLoaderPath(dir.Value());
    }
    const bool registered = m_engine.Phase() == AttachPhase::Grace && dir && RegistrationMatches(options.loaderPath);
    const bool absent = unpublished && TrayVisible(pid) && InstanceAbsent(pid);
    const auto action = m_engine.OnTimeout(::GetTickCount64(), registered, absent);
    if (action == FallbackAction::None)
    {
        ArmDeadline();
        return;
    }
    if (action == FallbackAction::InjectAndWarnEarlyLoad)
    {
        GP_LOG_WARN("host", "early loading may have failed: explorer pid={}", pid);
    }
    // 重试由主循环的一次性期限驱动，禁用服务内部的同步重试。
    options.retries = 0;
    const bool bridge = HasTaskbarBridge(pid);
    LARGE_INTEGER begin{}, end{};
    ::QueryPerformanceCounter(&begin);
    const auto hr = dir ? services::injector::InjectLoader(pid, options) : dir.Error();
    ::QueryPerformanceCounter(&end);
    GP_LOG_INFO("boot", "host={} pid={} event=Fallback qpc={} end={} absent={} hr=0x{:08X} bridge={}",
                ::GetCurrentProcessId(), pid, begin.QuadPart, end.QuadPart, absent, static_cast<DWORD>(hr), bridge);
    if (m_engine.OnInjectionResult(pid, hr, ::GetTickCount64()))
    {
        GP_LOG_WARN("host", "fallback stopped after three failures: pid={}, hr=0x{:08X}", pid, static_cast<DWORD>(hr));
        m_tray.SetTooltipKey("host.tooltip.auto_load_stopped");
        m_tray.ShowWarning(base::i18n::GetString("host.warning.load_failed_title"),
                           base::i18n::GetString("host.warning.load_failed_body"));
    }
    else if (!bridge && m_engine.CanRetryOnBridge())
    {
        WatchTaskbarBridge(pid);
    }
    ArmDeadline();
}

void Supervisor::ScanConflicts(DWORD explorerPid) noexcept
{
    m_conflictScannedOnce = true;
    const ConflictScanResult scan = DetectLiveConflicts(explorerPid);

    if (scan.flags != m_publishedConflictFlags)
    {
        m_ipc.PublishConflicts(scan.flags);
        m_publishedConflictFlags = scan.flags;
    }

    if (scan.conflicts.empty())
    {
        return;
    }

    std::vector<DetectedConflict> newlyDetected;
    try
    {
        for (const auto& item : scan.conflicts)
        {
            GP_LOG_WARN("host", "detected conflicting software '{}' (flag=0x{:08X}, evidence='{}')", item.displayName,
                        item.flag, item.evidence);
            if ((item.flag & ~m_notifiedConflictFlags) != 0U)
            {
                newlyDetected.push_back(item);
            }
        }
    }
    catch (...)
    {
        return;
    }

    if (!newlyDetected.empty())
    {
        m_notifiedConflictFlags |= scan.flags;
        const std::wstring message = FormatConflictWarningMessage(newlyDetected);
        if (!message.empty())
        {
            m_tray.ShowWarning(base::i18n::GetString("host.warning.conflict_title"), message);
        }
    }
}
} // namespace gp::apps::host
