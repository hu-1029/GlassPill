#pragma once

// 任务栏 Shell 状态到目标外观的状态机（B09-S1 骨架，完整实现在 B09-S4）。

#include <gp/base/core/noncopyable.h>

#include "settings_model.h"

namespace gp::features::taskbar_transparency
{

/// 根据多显示器 Shell 状态与用户设置计算各显示器目标形态与材质的状态机。
class StateMachine final : private base::core::NonMovable
{
  public:
    StateMachine() = default;
    ~StateMachine() noexcept = default;

    /// 以初始设置重置状态机（B09-S1 仅保存设置快照）。
    void Start(const TransparencySettings& settings) noexcept;

    /// 清空运行期状态快照（幂等，永不抛异常）。
    void Stop() noexcept;

    /// 更新设置快照（B09-S1 仅保存最新设置）。
    void OnSettingsChanged(const TransparencySettings& settings) noexcept;

    [[nodiscard]] const TransparencySettings& Settings() const noexcept
    {
        return m_settings;
    }

  private:
    TransparencySettings m_settings{};
    bool m_started = false;
};

} // namespace gp::features::taskbar_transparency
