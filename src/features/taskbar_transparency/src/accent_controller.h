#pragma once

// 任务栏 DWM 层特效与防回滚控制器（B09-S1 骨架，完整实现在 B09-S2）。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>
#include <gp/engine/runtime/feature_context.h>

#include "settings_model.h"

namespace gp::features::taskbar_transparency
{

/// 负责任务栏窗口 DWM 特效、防回滚挂钩及椭圆形态点击穿透区域管理的子组件。
class AccentController final : private base::core::NonMovable
{
  public:
    AccentController() = default;
    ~AccentController() noexcept = default;

    /// 启动 DWM 控制器（B09-S1 空实现，仅记录启动状态）。
    [[nodiscard]] HRESULT Start(engine::runtime::FeatureContext& context) noexcept;

    /// 停止 DWM 控制器并撤销全部修改（幂等，永不抛异常）。
    void Stop() noexcept;

    /// 响应透明任务栏设置变更（B09-S1 空实现）。
    void OnSettingsChanged(const TransparencySettings& settings) noexcept;

    [[nodiscard]] bool IsStarted() const noexcept
    {
        return m_started;
    }

  private:
    bool m_started = false;
};

} // namespace gp::features::taskbar_transparency
