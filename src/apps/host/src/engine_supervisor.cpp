#include "engine_supervisor.h"

#include <algorithm>
#include <iterator>

namespace gp::apps::host
{
namespace
{
using contracts::ipc::EngineStatus;
constexpr uint32_t kMaxFailures = 3U;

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
    m_deadline.reset();
}

void EngineSupervisor::OnTaskbarCreated(uint64_t now) noexcept
{
    if (m_phase == AttachPhase::WaitingTaskbar || (m_phase == AttachPhase::Observing && !IsAttached(m_status)))
    {
        m_phase = AttachPhase::Grace;
        m_deadline = now + kAttachGraceMs;
    }
}

EngineChanges EngineSupervisor::OnEngineStatus(const contracts::ipc::EngineSection& engine)
{
    EngineChanges changes;
    if (!m_pid || engine.enginePid != m_pid)
    {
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

FallbackAction EngineSupervisor::OnTimeout(uint64_t now, bool registrationMatches) noexcept
{
    if (!m_deadline || now < *m_deadline)
    {
        return FallbackAction::None;
    }
    const bool warn = m_phase == AttachPhase::Grace && registrationMatches;
    m_deadline.reset();
    m_phase = AttachPhase::Injecting;
    return warn ? FallbackAction::InjectAndWarnEarlyLoad : FallbackAction::Inject;
}

bool EngineSupervisor::OnInjectionResult(uint32_t pid, bool success, uint64_t now) noexcept
{
    if (pid != m_pid || m_phase != AttachPhase::Injecting)
    {
        return false;
    }
    if (success)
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
    m_deadline = now + kRetryDelayMs;
    return false;
}

} // namespace gp::apps::host
