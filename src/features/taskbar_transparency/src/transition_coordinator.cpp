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
    return type == TaskbarEffect::Transparent || type == TaskbarEffect::Acrylic || type == TaskbarEffect::Blur;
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
    if (it != m_tracks.end() && (!themeOnly || it->second.target.effect.type != TaskbarEffect::SystemDefault))
    {
        Change(monitor, it->second.target, 0);
    }
}

void TransitionCoordinator::Change(HMONITOR monitor, VisualTarget target, uint32_t durationMs)
{
    auto& track = m_tracks[monitor];
    const auto previous = track.target;
    // 展开中的实际外窗仍是胶囊策略。反向收拢复用现有衬底，不能重新铺满。
    const bool moving = track.phase == Phase::Expand || track.phase == Phase::Contract;
    const bool capsule = previous.IsCapsule() || moving;
    track = {target, Phase::Normal, {}};

    if (durationMs)
    {
        if (capsule && !target.IsCapsule())
        {
            m_executor.ClearRegion(monitor);
            track.phase = Phase::Expand;
        }
        else if (target.IsCapsule() && (!capsule || moving))
        {
            track.phase = Phase::Contract;
        }
        else if (!target.IsCapsule() && target.effect.type == TaskbarEffect::SystemDefault &&
                 previous.effect.type != TaskbarEffect::SystemDefault)
        {
            track.phase = Phase::Restore;
        }
        else if (m_cover && !capsule && !target.IsCapsule() && previous.effect.type != target.effect.type &&
                 TransparentMaterial(previous.effect.type) && TransparentMaterial(target.effect.type))
        {
            track.phase = Phase::Cover;
            durationMs = std::min(60U, durationMs / 2);
        }
    }

    const auto phase = track.phase;
    if (phase == Phase::Normal || phase == Phase::Contract)
    {
        m_executor.ApplyDwm(monitor, target);
    }
    if (phase == Phase::Normal)
    {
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
                             current.phase = Phase::Normal;
                             if (phase != Phase::Contract)
                             {
                                 m_executor.ApplyDwm(monitor, target);
                             }
                             // DWM 已接手才撤掉衬底或还原原生属性。收拢则在此时放开命中区同步。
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
