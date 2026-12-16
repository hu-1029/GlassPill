#include "supervisor.h"

#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/base/os/paths.h>
#include <gp/contracts/ids/ids.h>
#include <gp/services/injector/injector.h>
#include <gp/services/registration/registration.h>

#include "conflict_detector.h"
#include "event_loop.h"
#include "tray_icon.h"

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

std::wstring_view Tooltip(EngineStatus status) noexcept
{
    switch (status)
    {
    case EngineStatus::NotLoaded:
        return L"GlassPill · 引擎未加载";
    case EngineStatus::Starting:
        return L"GlassPill · 引擎启动中";
    case EngineStatus::Running:
        return L"GlassPill · 引擎运行中";
    case EngineStatus::Degraded:
        return L"GlassPill · 部分功能不可用";
    case EngineStatus::SafeMode:
        return L"GlassPill · 安全模式";
    case EngineStatus::Stopping:
        return L"GlassPill · 引擎停止中";
    case EngineStatus::Faulted:
        return L"GlassPill · 引擎发生故障";
    default:
        return L"GlassPill · 引擎状态未知";
    }
}

std::wstring SafeModeMessage(SafeModeReason reason)
{
    std::wstring text;
    switch (reason)
    {
    case SafeModeReason::CrashLoop:
        text = L"资源管理器短时间内多次崩溃。";
        break;
    case SafeModeReason::ShiftKey:
        text = L"启动时按住了 Shift 键。";
        break;
    case SafeModeReason::UserForced:
        text = L"已在设置中启用安全模式。";
        break;
    case SafeModeReason::HostCommanded:
        text = L"宿主请求进入安全模式。";
        break;
    case SafeModeReason::UnsupportedBuild:
        text = L"当前 Windows 版本暂不受支持。";
        break;
    default:
        text = L"引擎未提供进入安全模式的原因。";
        break;
    }
    return text + L"确认问题已解决后，请打开设置中心 → 退出安全模式。";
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
    m_loop.SetDeadline(0, {});
    m_loop.SetWaitEntries({});
}

HRESULT Supervisor::Start() noexcept
try
{
    const auto hr = m_ipc.Open();
    if (FAILED(hr))
    {
        return hr;
    }
    // 宿主可能晚于桌面启动，不能只等下一次 TaskbarCreated。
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

void Supervisor::OnTaskbarCreated()
{
    if (!m_ipc.StatusEvent())
    {
        return;
    }
    // 广播可能先于旧进程句柄的唤醒被处理，必须重新确认归属。
    WatchExplorer();
    m_engine.OnTaskbarCreated(::GetTickCount64());
    ReadStatus();
    ArmDeadline();
}

void Supervisor::WatchExplorer()
{
    const auto pid = services::injector::FindShellExplorerPid();
    if (pid && (!m_process || pid.Value() != m_engine.ExplorerPid()))
    {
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
        m_tray.SetTooltip(m_process ? Tooltip(m_engine.Status()) : L"GlassPill · 等待资源管理器启动");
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
    m_loop.SetWaitEntries({{m_process.get(), [this] { OnExplorerExited(); }}, {m_ipc.StatusEvent(), onStatus}});
}

void Supervisor::OnExplorerExited()
{
    GP_LOG_INFO("host", "explorer exited: pid={}", m_engine.ExplorerPid());
    m_engine.OnExplorerExited();
    m_process.reset();
    m_loop.SetDeadline(0, {});
    UpdateWaitEntries();
    m_tray.SetTooltip(L"GlassPill · 等待资源管理器重启");
}

void Supervisor::ReadStatus()
{
    // 引擎可在任务栏之前上报安全模式。托盘就绪后再消费首次快照，以免提前用掉一次性通知。
    if (m_engine.Phase() == AttachPhase::WaitingTaskbar)
    {
        return;
    }
    contracts::ipc::EngineSection snapshot{};
    if (!m_engine.ExplorerPid() || !m_ipc.ReadEngine(snapshot))
    {
        return;
    }
    const auto changes = m_engine.OnEngineStatus(snapshot);
    if (changes.statusChanged)
    {
        m_tray.SetTooltip(Tooltip(m_engine.Status()));
    }
    if (changes.safeMode)
    {
        m_tray.ShowWarning(L"GlassPill 已进入安全模式", SafeModeMessage(*changes.safeMode));
    }
    for (const auto& id : changes.faulted)
    {
        m_tray.ShowWarning(L"GlassPill 功能故障",
                           L"功能“" + base::core::Utf8ToWide(id) + L"”运行出错，请检查设置或查看日志。");
    }
}

void Supervisor::ArmDeadline()
{
    if (const auto deadline = m_engine.Deadline())
    {
        m_loop.SetDeadline(*deadline, [this] { OnTimeout(); });
    }
    else
    {
        m_loop.SetDeadline(0, {});
    }
}

void Supervisor::OnTimeout()
{
    // 超时与状态事件可能同时就绪。使用最新快照，并只对仍受监护的同一桌面执行操作。
    ReadStatus();
    if (!m_engine.Deadline())
    {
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
        options.loaderPath = base::os::JoinPath(dir.Value(), contracts::ids::kLoaderDllName);
    }
    const bool registered = m_engine.Phase() == AttachPhase::Grace && dir && RegistrationMatches(options.loaderPath);
    const auto action = m_engine.OnTimeout(::GetTickCount64(), registered);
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
    const auto hr = dir ? services::injector::InjectLoader(pid, options) : dir.Error();
    if (m_engine.OnInjectionResult(pid, SUCCEEDED(hr), ::GetTickCount64()))
    {
        GP_LOG_WARN("host", "fallback stopped after three failures: pid={}, hr=0x{:08X}", pid, static_cast<DWORD>(hr));
        m_tray.SetTooltip(L"GlassPill · 已停止自动加载");
        m_tray.ShowWarning(L"GlassPill 引擎加载失败",
                           L"已连续三次加载失败，自动重试已停止。请检查安装文件和宿主日志。");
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
            m_tray.ShowWarning(L"GlassPill 检测到冲突软件", message);
        }
    }
}
} // namespace gp::apps::host
