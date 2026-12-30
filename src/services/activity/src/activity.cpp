#include <gp/services/activity/activity.h>

#include <algorithm>

namespace gp::services::activity
{
namespace
{
using namespace ipc;

auto Statuses(const Observation& input) noexcept
{
    return std::array{input.session,  input.foreground, input.power,
                      input.presence, input.animation,  input.notification};
}

uint32_t Reasons(const Observation& input, DisplayRect bounds, bool manual) noexcept
{
    uint32_t reasons = 0;
    if (manual)
        reasons |= Manual;
    if (input.suspended)
        reasons |= Suspended;
    if (input.locked)
        reasons |= Locked;
    if (input.remote)
        reasons |= Remote;
    if (input.idle)
        reasons |= Idle;
    if (input.saver)
        reasons |= Saver;
    if (input.lowBattery)
        reasons |= LowBattery;
    if (input.reducedMotion)
        reasons |= ReducedMotion;

    // 交集必须覆盖整屏。用四边比较避免大坐标面积溢出，亦不把跨屏窄条当成全屏。
    const auto& r = input.frame;
    if (input.visible && r.left <= bounds.left && r.top <= bounds.top && r.right >= bounds.right &&
        r.bottom >= bounds.bottom)
        reasons |= Fullscreen;
    // 通知状态不提供屏幕归属。其失败或全屏提示都不能单独停启任务。
    if (input.session != S_OK || input.foreground != S_OK || input.power != S_OK || input.presence != S_OK ||
        input.animation != S_OK)
        reasons |= Unavailable;
    return reasons;
}
} // namespace

HRESULT ActivityPolicy::Start(const ipc::DisplaySnapshot& displays, const Observation& input) noexcept
{
    if (m_displays.count)
        return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    const auto status = ipc::ValidateDisplays(displays);
    if (FAILED(status))
        return status;
    m_displays = displays;
    const auto result = Update(displays.epoch, input);
    if (FAILED(result))
        Stop();
    return result;
}

HRESULT ActivityPolicy::Update(ipc::DisplayEpoch epoch, const Observation& input) noexcept
{
    if (!m_displays.count || epoch != m_displays.epoch)
        return ipc::kDisplayStale;
    auto next = input;
    // 探测中断时保留最后已知的暂停位，同时用 Unavailable 阻止误恢复。
    if (next.session != S_OK)
    {
        next.locked = m_input.locked;
        next.remote = m_input.remote;
    }
    if (next.visible && (next.frame.left >= next.frame.right || next.frame.top >= next.frame.bottom))
        next.foreground = E_INVALIDARG;
    if (next.foreground != S_OK)
    {
        next.visible = m_input.visible;
        next.frame = m_input.frame;
    }
    if (next.power != S_OK)
    {
        next.saver = m_input.saver;
        next.lowBattery = m_input.lowBattery;
    }
    if (next.presence != S_OK)
        next.idle = m_input.idle;
    if (next.animation != S_OK)
        next.reducedMotion = m_input.reducedMotion;
    m_input = next;
    ++m_sequence;
    return S_OK;
}

HRESULT ActivityPolicy::SetManual(ipc::DisplayEpoch epoch, std::wstring_view source, bool paused) noexcept
{
    if (!m_displays.count || epoch != m_displays.epoch)
        return ipc::kDisplayStale;
    if (source.empty())
        m_manual = paused;
    else
    {
        uint32_t i = 0;
        while (i < m_displays.count && source != m_displays.targets[i].source)
            ++i;
        if (i == m_displays.count)
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        m_local[i] = paused;
    }
    ++m_sequence;
    return S_OK;
}

gp::Result<ipc::ActivityState> ActivityPolicy::Read(ipc::DisplayEpoch epoch, std::wstring_view source) const noexcept
{
    if (!m_displays.count || epoch != m_displays.epoch)
        return gp::Fail(ipc::kDisplayStale);
    for (uint32_t i = 0; i < m_displays.count; ++i)
    {
        const auto& target = m_displays.targets[i];
        if (source != target.source)
            continue;
        ipc::ActivityState state{};
        state.epoch = epoch;
        state.sequence = m_sequence;
        state.display = target.key;
        std::copy(source.begin(), source.end(), state.source);
        state.reasons = Reasons(m_input, target.bounds, m_manual || m_local[i]);
        state.blocked = state.reasons ? ipc::kContinuousWork : 0U;
        return state;
    }
    return gp::Fail(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
}

gp::Result<Probe> ActivityPolicy::Inspect(ipc::DisplayEpoch epoch, Capability capability) const noexcept
{
    using contracts::settings::ProbeOutcome;
    if (!m_displays.count || epoch != m_displays.epoch)
        return gp::Fail(ipc::kDisplayStale);
    if (capability >= Capability::Count)
        return gp::Fail(E_INVALIDARG);
    const auto status = Statuses(m_input)[static_cast<size_t>(capability)];
    const auto outcome = status == S_OK
                             ? ProbeOutcome::Verified
                             : (status == ipc::kDisplayUnsupported || status == E_NOTIMPL ? ProbeOutcome::Unsupported
                                                                                          : ProbeOutcome::Failed);
    return Probe{epoch,
                 m_displays.build,
                 m_displays.revision,
                 m_displays.architecture,
                 capability,
                 outcome,
                 status,
                 m_sequence,
                 capability == Capability::Notification && status == S_OK && m_input.notificationFullscreen};
}

void ActivityPolicy::Stop() noexcept
{
    m_displays = {};
    m_manual = false;
    m_local = {};
    m_input = {};
}
} // namespace gp::services::activity
