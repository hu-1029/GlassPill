#pragma once

// 任务栏 XAML 层背景、分割线与胶囊形态控制器（B09-S1 骨架，完整实现在 B09-S3）。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>
#include <gp/engine/runtime/feature_context.h>

#include "settings_model.h"

namespace gp::features::taskbar_transparency
{

/// 负责任务栏 XAML 可视树规则应用、背景消除与胶囊几何调整的子组件。
class XamlBackground final : private base::core::NonMovable
{
  public:
    XamlBackground() = default;
    ~XamlBackground() noexcept = default;

    /// 启动 XAML 背景控制器（B09-S1 空实现，仅校验构建对应的规则草案视图）。
    [[nodiscard]] HRESULT Start(engine::runtime::FeatureContext& context) noexcept;

    /// 停止 XAML 背景控制器并恢复全部属性（幂等，永不抛异常）。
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
