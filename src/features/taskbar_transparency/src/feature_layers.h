#pragma once

// 透明任务栏内部子组件生命周期抽象（模块私有头文件，严禁对外暴露）。
// 生产环境封装 AccentController / XamlBackground / ShellStateSource；单元测试可注入替身验证
// 部分启动失败逆序回滚、降级状态上报、热更新动画时长与开关重启用。

#include <gp/base/core/win32.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/engine/dwm/effect.h>
#include <gp/engine/runtime/feature.h>
#include <gp/engine/runtime/feature_context.h>
#include <gp/engine/shell/shell_state.h>
#include <gp/engine/xaml/animation.h>

#include "settings_model.h"
#include "state_machine.h"
#include "transition_coordinator.h"

#include <functional>
#include <memory>

namespace gp::features::taskbar_transparency::detail
{

/// DWM 层子组件生命周期与特效应用抽象。
class IDwmLayer
{
  public:
    virtual ~IDwmLayer() = default;

    /// 先订阅窗口事件。全宽任务栏在注册背景规则之后再枚举已有窗口。
    [[nodiscard]] virtual HRESULT Start(engine::runtime::FeatureContext& context,
                                        const TransparencySettings& settings) noexcept = 0;
    [[nodiscard]] virtual HRESULT EnableProtection() noexcept = 0;

    /// 幂等停止并恢复所有受管任务栏窗口。
    virtual void Stop() noexcept = 0;

    virtual void OnSettingsChanged(const TransparencySettings& settings) noexcept = 0;
    [[nodiscard]] virtual HRESULT Apply(HMONITOR monitor, VisualTarget target) noexcept = 0;
    [[nodiscard]] virtual HRESULT ClearRegion(HMONITOR monitor) noexcept = 0;
    [[nodiscard]] virtual HRESULT DegradedReason() const noexcept = 0;
};

/// XAML 层子组件生命周期与外观渲染抽象。
class IXamlLayer
{
  public:
    virtual ~IXamlLayer() = default;

    /// 启动 XAML 层；返回 S_OK 表示完整启动，S_FALSE 表示降级启动（XAML 不可用，仅用 DWM），FAILED 表示硬失败。
    [[nodiscard]] virtual HRESULT Start(engine::runtime::FeatureContext& context,
                                        const TransparencySettings& settings) noexcept = 0;

    /// 幂等停止并按当前 TransitionMs 带动画还原 XAML 属性。
    virtual void Stop() noexcept = 0;

    virtual void OnSettingsChanged(const TransparencySettings& settings) noexcept = 0;
    virtual void Forget(HMONITOR monitor) noexcept = 0;
    [[nodiscard]] virtual HRESULT SetAppearance(HMONITOR monitor, contracts::settings::TaskbarShape effectiveShape,
                                                engine::dwm::WindowEffect effect, CapsuleMetrics metrics,
                                                engine::xaml::TransitionSpec transition, Phase phase,
                                                TransitionExecutor::Completion completed) noexcept = 0;
    [[nodiscard]] virtual bool IsStarted() const noexcept = 0;
    [[nodiscard]] virtual HRESULT DegradedReason() const noexcept = 0;
};

/// Shell 状态监听子组件抽象。
class IShellLayer
{
  public:
    using Callback = std::function<void(const engine::shell::ShellState&, const engine::shell::ShellStateDiff&)>;

    virtual ~IShellLayer() = default;

    /// 订阅 Shell 状态并填充初始快照；返回 FAILED 时触发上游子组件逆序回滚。
    [[nodiscard]] virtual HRESULT Start(engine::runtime::FeatureContext& context, Callback callback,
                                        engine::shell::ShellState& initialState) noexcept = 0;

    /// 幂等退订 Shell 状态通知。
    virtual void Stop() noexcept = 0;

    [[nodiscard]] virtual HMONITOR PrimaryMonitor() const noexcept = 0;
};

/// 使用外部注入的子组件替身创建功能实例，仅供本模块单元测试验证边界生命周期场景。
[[nodiscard]] std::unique_ptr<engine::runtime::IFeature> CreateTaskbarTransparencyFeatureForTest(
    std::unique_ptr<IDwmLayer> dwmLayer, std::unique_ptr<IXamlLayer> xamlLayer, std::unique_ptr<IShellLayer> shellLayer,
    StateMachineOptions options = {});

} // namespace gp::features::taskbar_transparency::detail
