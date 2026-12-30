#pragma once

#include <gp/contracts/ipc/display_snapshot.h>

#include <algorithm>

namespace gp::contracts::ipc
{
inline constexpr uint32_t kActivityVersion = 1;

enum PauseReason : uint32_t
{
    Idle = 1,
    Fullscreen = 2,
    Locked = 4,
    Saver = 8,
    Remote = 16,
    Manual = 32,
    Suspended = 64,
    LowBattery = 128,
    ReducedMotion = 256,
    Unavailable = 512
};
inline constexpr uint32_t kPauseReasons =
    Idle | Fullscreen | Locked | Saver | Remote | Manual | Suspended | LowBattery | ReducedMotion | Unavailable;

enum ActivityWork : uint32_t
{
    Sampling = 1,
    Decoding = 2,
    Presenting = 4,
    Redrawing = 8
};
inline constexpr uint32_t kContinuousWork = Sampling | Decoding | Presenting | Redrawing;

// 每个逻辑源一个值。复制屏共用源，不能以键 0 或数组下标寻址。
struct ActivityState
{
    uint32_t length = sizeof(ActivityState);
    uint32_t version = kActivityVersion;
    DisplayEpoch epoch;
    uint64_t sequence = 0;
    uint64_t display = 0;
    wchar_t source[32]{};
    uint32_t reasons = 0;
    uint32_t blocked = 0;
};
static_assert(sizeof(ActivityState) == 112 && std::is_trivially_copyable_v<ActivityState>);

[[nodiscard]] inline HRESULT ValidateActivity(const ActivityState& state, const DisplayTarget& target,
                                              DisplayEpoch epoch, uint64_t after) noexcept
{
    if (state.version != kActivityVersion)
        return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (state.length != sizeof(state) || !state.epoch.session || !state.epoch.generation || !state.sequence ||
        !state.source[0] || state.source[31] || target.source[31] || (state.reasons & ~kPauseReasons) ||
        state.blocked != (state.reasons ? kContinuousWork : 0U))
        return E_INVALIDARG;
    if (state.epoch != epoch || state.sequence <= after || state.display != target.key ||
        std::wstring_view(state.source) != target.source)
        return kDisplayStale;
    return S_OK;
}

// 模块内部每个来源各持有一份。仅在停启成功后记账，允许失败重试及用户在暂停期间关闭。
struct ActivityChange
{
    uint32_t pause = 0;
    uint32_t resume = 0;
};

class ActivityGate
{
  public:
    [[nodiscard]] gp::Result<ActivityChange> Plan(const ActivityState& state, const DisplayTarget& target,
                                                  DisplayEpoch epoch, uint32_t running) noexcept
    {
        if (running & ~kContinuousWork)
            return gp::Fail(E_INVALIDARG);
        const auto status = ValidateActivity(state, target, epoch, m_sequence);
        if (FAILED(status))
            return gp::Fail(status);
        if (m_sequence && (epoch != m_epoch || std::wstring_view(m_source) != state.source))
            return gp::Fail(kDisplayStale);
        m_epoch = epoch;
        m_sequence = state.sequence;
        std::copy_n(state.source, 32, m_source);
        m_paused &= ~running;
        m_change = {running & state.blocked, m_paused & ~state.blocked};
        return m_change;
    }

    // 只登记本轮已执行成功的位。取消后的迟到回执不能重新取得恢复权。
    [[nodiscard]] HRESULT Confirm(uint64_t sequence, uint32_t completed) noexcept
    {
        if (!sequence || sequence != m_sequence)
            return kDisplayStale;
        if (completed & ~(m_change.pause | m_change.resume))
            return E_INVALIDARG;
        m_paused = (m_paused | (completed & m_change.pause)) & ~(completed & m_change.resume);
        CancelPending(completed);
        return S_OK;
    }

    void Cancel(uint32_t work = kContinuousWork) noexcept
    {
        m_paused &= ~work;
        CancelPending(work);
    }

  private:
    void CancelPending(uint32_t work) noexcept
    {
        m_change.pause &= ~work;
        m_change.resume &= ~work;
    }
    DisplayEpoch m_epoch{};
    uint64_t m_sequence = 0;
    wchar_t m_source[32]{};
    ActivityChange m_change{};
    uint32_t m_paused = 0;
};
} // namespace gp::contracts::ipc
