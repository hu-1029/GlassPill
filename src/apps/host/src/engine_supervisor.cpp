#include "engine_supervisor.h"

#include <gp/contracts/ipc/protocol.h>

#include <algorithm>
#include <iterator>

namespace gp::apps::host
{
namespace
{
using contracts::ipc::EngineStatus;
constexpr uint32_t kMaxFailures = 3U;
// 慢启动时实测 TaskbarCreated 比 SHOW 晚 10.285 秒。广播丢失时也必须有界。
constexpr uint64_t kBroadcastLimitMs = 12000U;

bool IsAttached(EngineStatus status) noexcept
{
    // Degraded 表示引擎已经运行、部分功能异常。安全模式也必须保留，不能再次加载。
    return status == EngineStatus::Running || status == EngineStatus::Degraded || status == EngineStatus::SafeMode;
}
} // namespace

void EngineSupervisor::OnExplorerAppeared(uint32_t pid) noexcept
{
    if (pid && pid != m_pid)
    {
        OnExplorerExited();
        m_pid = pid;
        m_phase = AttachPhase::WaitingTaskbar;
    }
}

void EngineSupervisor::OnExplorerExited() noexcept
{
    m_pid = 0;
    m_status = EngineStatus::NotLoaded;
    m_phase = AttachPhase::WaitingExplorer;
    m_failures = 0;
    m_seenVisibleTray = false;
    m_seenBroadcast = false;
    m_seenBridge = false;
    m_retryOnTray = false;
    m_deadline.reset();
}

void EngineSupervisor::OnTaskbarCreated(uint64_t now, bool trayVisible, bool broadcast) noexcept
{
    m_seenBroadcast |= broadcast && trayVisible;
    if (m_phase == AttachPhase::WaitingTaskbar || (m_phase == AttachPhase::Observing && !IsAttached(m_status)))
    {
        m_phase = AttachPhase::Grace;
        m_regularDeadline = now + kAttachGraceMs;
        m_deadline = m_regularDeadline;
    }
    // 启动快照可能只看到隐藏窗口，直到收到广播才可见。每个 PID 只提前核实一次。
    if (m_phase == AttachPhase::Grace && trayVisible && !m_seenVisibleTray)
    {
        m_seenVisibleTray = true;
        m_deadline = std::min(now, *m_deadline);
    }
    else if (m_phase == AttachPhase::Retry && trayVisible && broadcast && m_retryOnTray)
    {
        // 只消费真正的 TaskbarCreated，不把重复的窗口快照当作就绪。
        m_retryOnTray = false;
        m_deadline = std::min(now, *m_deadline);
    }
}

bool EngineSupervisor::CanRetryOnBridge() const noexcept
{
    // 子窗口不保证诊断连接已就绪。只允许提前第二次，保留广播和最后一次机会。
    return m_phase == AttachPhase::Retry && m_failures == 1 && m_retryOnTray && !m_seenBroadcast && !m_seenBridge;
}

bool EngineSupervisor::ShouldDeferTrayIcon(uint64_t now) const noexcept
{
    // 可见窗口不保证托盘已能响应。先处理已到期的请求和首次缺少端点后的短期等待。
    return (m_deadline && *m_deadline <= now) || CanRetryOnBridge() || m_phase == AttachPhase::Injecting;
}

void EngineSupervisor::OnTaskbarBridge(uint32_t pid, uint64_t now) noexcept
{
    if (pid == m_pid && CanRetryOnBridge())
    {
        m_seenBridge = true;
        m_deadline = std::min(now, *m_deadline);
    }
}

EngineChanges EngineSupervisor::OnEngineStatus(const contracts::ipc::EngineSection& engine)
{
    EngineChanges changes;
    if (!m_pid || engine.enginePid != m_pid)
    {
        // 宿主跨 Explorer 重启持有映射。旧 PID 的完整发布不能代表新进程已启动引擎。
        const bool empty = !engine.enginePid && !engine.statusSeq && engine.status == EngineStatus::NotLoaded;
        const bool other =
            engine.enginePid && engine.statusSeq && !contracts::ipc::IsSeqWriteInProgress(engine.statusSeq);
        changes.unpublishedForCurrentPid = m_pid && (empty || other);
        return changes;
    }

    changes.statusChanged = m_status != engine.status;
    m_status = engine.status;
    if (IsAttached(m_status))
    {
        m_phase = AttachPhase::Observing;
        m_deadline.reset();
        m_failures = 0;
    }
    if (changes.statusChanged && m_status == EngineStatus::SafeMode)
    {
        changes.safeMode = engine.safeModeReason;
    }

    const auto count = std::min<size_t>(engine.featureCount, contracts::ipc::kMaxFeatureSlots);
    for (size_t i = 0; i < count; ++i)
    {
        const auto& slot = engine.features[i];
        if (slot.status == contracts::ipc::FeatureStatus::Faulted && slot.id[0])
        {
            const auto end = std::find(std::begin(slot.id), std::end(slot.id), '\0');
            const auto [it, inserted] = m_reported.emplace(std::begin(slot.id), end);
            if (inserted)
            {
                changes.faulted.push_back(*it);
            }
        }
    }
    return changes;
}

FallbackAction EngineSupervisor::OnTimeout(uint64_t now, bool registrationMatches, bool engineAbsent) noexcept
{
    if (!m_deadline || now < *m_deadline)
    {
        return FallbackAction::None;
    }
    if (now < m_regularDeadline && (!engineAbsent || m_status != EngineStatus::NotLoaded))
    {
        // 启动中或证据不足只等到原期限，重复广播也不能重新计时。
        m_deadline = m_regularDeadline;
        return FallbackAction::None;
    }
    const bool warn = m_phase == AttachPhase::Grace && registrationMatches;
    m_deadline.reset();
    m_phase = AttachPhase::Injecting;
    return warn ? FallbackAction::InjectAndWarnEarlyLoad : FallbackAction::Inject;
}

bool EngineSupervisor::OnInjectionResult(uint32_t pid, HRESULT result, uint64_t now) noexcept
{
    if (pid != m_pid || m_phase != AttachPhase::Injecting)
    {
        return false;
    }
    if (SUCCEEDED(result))
    {
        // 调用成功不等于引擎已运行，托盘仍以引擎实际发布的状态为准。
        m_phase = AttachPhase::Observing;
        m_failures = 0;
        return false;
    }
    if (++m_failures >= kMaxFailures)
    {
        m_phase = AttachPhase::Stopped;
        return true;
    }
    m_phase = AttachPhase::Retry;
    // 仅在广播前连续两次找不到端点时保留最后一次机会。其他失败仍按原间隔重试。
    const bool missing = m_seenVisibleTray && !m_seenBroadcast && result == HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    const bool reserveLast = missing && m_retryOnTray && m_failures == kMaxFailures - 1;
    m_retryOnTray = missing;
    m_regularDeadline = now + (reserveLast ? kBroadcastLimitMs : kRetryDelayMs);
    m_deadline = m_regularDeadline;
    return false;
}

} // namespace gp::apps::host
