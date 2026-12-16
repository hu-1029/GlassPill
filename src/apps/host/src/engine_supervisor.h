#pragma once

#include <gp/contracts/ipc/shared_state.h>

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace gp::apps::host
{

inline constexpr uint64_t kAttachGraceMs = 3000U;
inline constexpr uint64_t kRetryDelayMs = 1000U;

enum class AttachPhase
{
    WaitingExplorer,
    WaitingTaskbar,
    Grace,
    Injecting,
    Retry,
    Observing,
    Stopped
};

enum class FallbackAction
{
    None,
    Inject,
    InjectAndWarnEarlyLoad
};

struct EngineChanges
{
    bool statusChanged = false;
    std::optional<contracts::ipc::SafeModeReason> safeMode;
    std::vector<std::string> faulted;
};

/// 所有时间都由调用者传入。进程更换时丢弃旧期限和失败计数，保留本次宿主会话的功能通知记录。
class EngineSupervisor
{
  public:
    void OnExplorerAppeared(uint32_t pid) noexcept;
    void OnExplorerExited() noexcept;
    void OnTaskbarCreated(uint64_t now) noexcept;
    EngineChanges OnEngineStatus(const contracts::ipc::EngineSection& engine);
    [[nodiscard]] FallbackAction OnTimeout(uint64_t now, bool registrationMatches) noexcept;
    /// 仅在本次失败触发停止时返回 true，供宿主提示。
    [[nodiscard]] bool OnInjectionResult(uint32_t pid, bool success, uint64_t now) noexcept;

    [[nodiscard]] uint32_t ExplorerPid() const noexcept
    {
        return m_pid;
    }
    [[nodiscard]] AttachPhase Phase() const noexcept
    {
        return m_phase;
    }
    [[nodiscard]] contracts::ipc::EngineStatus Status() const noexcept
    {
        return m_status;
    }
    [[nodiscard]] std::optional<uint64_t> Deadline() const noexcept
    {
        return m_deadline;
    }

  private:
    uint32_t m_pid = 0;
    AttachPhase m_phase = AttachPhase::WaitingExplorer;
    contracts::ipc::EngineStatus m_status = contracts::ipc::EngineStatus::NotLoaded;
    std::optional<uint64_t> m_deadline;
    uint32_t m_failures = 0;
    std::set<std::string> m_reported;
};

} // namespace gp::apps::host
