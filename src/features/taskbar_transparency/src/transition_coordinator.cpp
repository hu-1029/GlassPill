#include "transition_coordinator.h"

#include <algorithm>
#include <utility>

namespace gp::features::taskbar_transparency
{
namespace
{
using contracts::settings::TaskbarEffect;

bool TransparentMaterial(TaskbarEffect type) noexcept
{
    return type == TaskbarEffect::Transparent || type == TaskbarEffect::Acrylic;
}
} // namespace

VisualTarget TransitionCoordinator::Target(HMONITOR monitor, VisualTarget fallback) const noexcept
{
    const auto it = m_tracks.find(monitor);
    return it == m_tracks.end() ? fallback : it->second.target;
}

void TransitionCoordinator::Refresh(HMONITOR monitor, bool themeOnly)
{
    const auto it = m_tracks.find(monitor);
    if (it != m_tracks.end() && (!themeOnly || it->second.target.type != TaskbarEffect::SystemDefault))
    {
        Change(monitor, it->second.target, 0);
    }
}

void TransitionCoordinator::Change(HMONITOR monitor, VisualTarget target, uint32_t durationMs)
{
    auto& track = m_tracks[monitor];
    const auto previous = track.target;
    track = {target, {}};
    Phase phase = Phase::Normal;

    if (durationMs)
    {
        if (target.type == TaskbarEffect::SystemDefault && previous.type != TaskbarEffect::SystemDefault)
        {
            phase = Phase::Restore;
        }
        else if (m_cover && previous.type != target.type && TransparentMaterial(previous.type) &&
                 TransparentMaterial(target.type))
        {
            phase = Phase::Cover;
            durationMs = std::min(60U, durationMs / 2);
        }
    }

    if (phase == Phase::Normal)
    {
        m_executor.ApplyDwm(monitor, target);
        m_executor.ApplyXaml(monitor, target, phase, durationMs, {});
        return;
    }

    // 每次改目标、拔屏或停止都会销毁旧令牌。即使完成通知已经排队也不能回写。
    track.pending = std::make_shared<int>(0);
    m_executor.ApplyXaml(monitor, target, phase, durationMs,
                         [this, monitor, target, phase, durationMs, ticket = std::weak_ptr<void>(track.pending)] {
                             if (ticket.expired())
                             {
                                 return;
                             }
                             auto& current = m_tracks.at(monitor);
                             current.pending.reset();
                             m_executor.ApplyDwm(monitor, target);
                             // DWM 已接手才还原原生属性。
                             m_executor.ApplyXaml(monitor, target, Phase::Normal,
                                                  phase == Phase::Cover ? durationMs : 0U, {});
                         });
}

void TransitionCoordinator::Forget(HMONITOR monitor) noexcept
{
    m_tracks.erase(monitor);
}

void TransitionCoordinator::Stop() noexcept
{
    m_tracks.clear();
}
} // namespace gp::features::taskbar_transparency
