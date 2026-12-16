#pragma once

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>

#include "settings_model.h"

#include <functional>
#include <map>
#include <memory>

namespace gp::features::taskbar_transparency
{
struct VisualTarget
{
    contracts::settings::TaskbarShape shape = contracts::settings::TaskbarShape::FullWidth;
    engine::dwm::WindowEffect effect{};

    [[nodiscard]] bool IsCapsule() const noexcept
    {
        return shape != contracts::settings::TaskbarShape::FullWidth;
    }
};

enum class Phase
{
    Normal,
    Restore,
    Cover,
    Expand,
    Contract
};

struct TransitionExecutor
{
    using Completion = std::function<void()>;
    virtual ~TransitionExecutor() = default;
    virtual void ClearRegion(HMONITOR monitor) = 0;
    virtual void ApplyDwm(HMONITOR monitor, VisualTarget target) = 0;
    // 完成通知与状态变更均在引擎 STA 串行执行。
    virtual void ApplyXaml(HMONITOR monitor, VisualTarget target, Phase phase, uint32_t durationMs,
                           Completion completed) = 0;
};

// 透明材质之间的短暂原生背景遮罩留待 B11 对比。
inline constexpr bool kCoverMaterialSwitch = false;

class TransitionCoordinator final : private base::core::NonMovable
{
  public:
    explicit TransitionCoordinator(TransitionExecutor& executor, bool cover = kCoverMaterialSwitch) noexcept
        : m_executor(executor), m_cover(cover)
    {
    }

    void Change(HMONITOR monitor, VisualTarget target, uint32_t durationMs);
    void Refresh(HMONITOR monitor, bool themeOnly);
    [[nodiscard]] VisualTarget Target(HMONITOR monitor, VisualTarget fallback) const noexcept;
    void Forget(HMONITOR monitor) noexcept;
    void Stop() noexcept;

  private:
    struct Track
    {
        VisualTarget target;
        Phase phase = Phase::Normal;
        std::shared_ptr<void> pending;
    };

    TransitionExecutor& m_executor;
    bool m_cover;
    std::map<HMONITOR, Track> m_tracks;
};
} // namespace gp::features::taskbar_transparency
