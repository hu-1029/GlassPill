#include <gp/base/core/scope.h>
#include <gp/base/log/log.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/settings/general.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/engine/runtime/feature.h>
#include <gp/engine/runtime/feature_context.h>
#include <gp/engine/runtime/startup_timing.h>
#include <gp/engine/shell/monitor.h>
#include <gp/engine/shell/shell_state.h>
#include <gp/engine/shell/taskbar_locator.h>
#include <gp/engine/xaml/animation.h>
#include <gp/features/taskbar_transparency/factory.h>

#include "accent_controller.h"
#include "feature_layers.h"
#include "settings_model.h"
#include "state_machine.h"
#include "transition_coordinator.h"
#include "xaml_background.h"

#include <wil/resource.h>

#include <algorithm>
#include <array>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace gp::features::taskbar_transparency
{
namespace
{

constexpr uint32_t kMinSupportedBuild = 22621U;
constexpr std::array<std::string_view, 1> kConflictsWith = {"taskbar_classic"};

[[nodiscard]] HMONITOR FindPrimaryMonitorHandle() noexcept
{
    const auto monitors = engine::shell::EnumerateMonitors();
    const auto* primary = engine::shell::FindPrimaryMonitor(monitors);
    return primary != nullptr ? primary->handle : nullptr;
}

/// 判断会影响现有窗口视觉或覆盖范围的结构性设置是否发生变化。
/// TransitionMs 变更通过状态机与 XAML 层的即时刷新生效，不强迫静止窗口重播过渡。
[[nodiscard]] bool HasStructuralSettingsChanged(const TransparencySettings& a, const TransparencySettings& b) noexcept
{
    if (a.applyToSecondary != b.applyToSecondary || a.hideBorder != b.hideBorder)
    {
        return true;
    }
    return a.capsule != b.capsule;
}

class DefaultDwmLayer final : public detail::IDwmLayer
{
  public:
    explicit DefaultDwmLayer(const TransitionCoordinator* transitions) noexcept : m_controller(transitions) {}

    [[nodiscard]] AccentController& Controller() noexcept
    {
        return m_controller;
    }

    [[nodiscard]] HRESULT Start(engine::runtime::FeatureContext& context,
                                const TransparencySettings& settings) noexcept override
    {
        return m_controller.StartEffects(context, settings);
    }

    [[nodiscard]] HRESULT EnableProtection() noexcept override
    {
        return m_controller.EnableProtection();
    }

    void Stop() noexcept override
    {
        m_controller.Stop();
    }

    void OnSettingsChanged(const TransparencySettings& settings) noexcept override
    {
        m_controller.OnSettingsChanged(settings);
    }

    [[nodiscard]] HRESULT Apply(HMONITOR monitor, VisualTarget target) noexcept override
    {
        HRESULT result = S_OK;
        for (const auto& bar : engine::shell::EnumerateTaskbars())
        {
            if (bar.monitor == monitor)
            {
                const HRESULT hr = m_controller.Apply(bar.hwnd, target.shape, target.effect, {});
                if (FAILED(hr) && SUCCEEDED(result))
                {
                    result = hr;
                }
            }
        }
        return result;
    }

    [[nodiscard]] HRESULT ClearRegion(HMONITOR monitor) noexcept override
    {
        HRESULT result = S_OK;
        for (const auto& bar : engine::shell::EnumerateTaskbars())
        {
            if (bar.monitor == monitor)
            {
                const HRESULT hr = m_controller.UpdateRegion(bar.hwnd, {}, 0);
                if (FAILED(hr) && SUCCEEDED(result))
                {
                    result = hr;
                }
            }
        }
        return result;
    }

    [[nodiscard]] HRESULT DegradedReason() const noexcept override
    {
        return m_controller.DegradedReason();
    }

  private:
    AccentController m_controller;
};

class DefaultXamlLayer final : public detail::IXamlLayer
{
  public:
    explicit DefaultXamlLayer(AccentController& accent) noexcept : m_background(accent) {}

    [[nodiscard]] HRESULT Start(engine::runtime::FeatureContext& context,
                                const TransparencySettings& settings) noexcept override
    {
        return m_background.Start(context, settings);
    }

    void Stop() noexcept override
    {
        m_background.Stop();
    }

    void OnSettingsChanged(const TransparencySettings& settings) noexcept override
    {
        m_background.OnSettingsChanged(settings);
    }

    void Forget(HMONITOR monitor) noexcept override
    {
        m_background.Forget(monitor);
    }

    [[nodiscard]] HRESULT SetAppearance(HMONITOR monitor, contracts::settings::TaskbarShape effectiveShape,
                                        engine::dwm::WindowEffect effect, CapsuleMetrics metrics,
                                        engine::xaml::TransitionSpec transition, Phase phase,
                                        TransitionExecutor::Completion completed) noexcept override
    {
        return m_background.SetAppearance(monitor, effectiveShape, effect, metrics, transition, phase,
                                          std::move(completed));
    }

    [[nodiscard]] bool IsStarted() const noexcept override
    {
        return m_background.IsStarted();
    }

    [[nodiscard]] HRESULT DegradedReason() const noexcept override
    {
        return m_background.DegradedReason();
    }

  private:
    XamlBackground m_background;
};

class DefaultShellLayer final : public detail::IShellLayer
{
  public:
    [[nodiscard]] HRESULT Start(engine::runtime::FeatureContext& context, Callback callback,
                                engine::shell::ShellState& initialState) noexcept override
    {
        try
        {
            initialState = {};
            if (auto* shellSource = context.Services().Get<engine::shell::ShellStateSource>(); shellSource != nullptr)
            {
                m_subscription = shellSource->Subscribe(
                    [cb = std::move(callback)](const engine::shell::ShellState& state,
                                               const engine::shell::ShellStateDiff& diff) noexcept {
                        if (cb)
                        {
                            cb(state, diff);
                        }
                    });
                if (m_subscription)
                {
                    initialState = shellSource->Current();
                    return S_OK;
                }
                context.LogWarn("shell state subscription unavailable; keeping static Desktop appearance");
            }

            for (const auto& monitor : engine::shell::EnumerateMonitors())
            {
                initialState.monitors.push_back({monitor.handle});
            }
            return S_FALSE;
        }
        catch (...)
        {
            m_subscription.reset();
            return E_OUTOFMEMORY;
        }
    }

    void Stop() noexcept override
    {
        m_subscription.reset();
    }

    [[nodiscard]] HMONITOR PrimaryMonitor() const noexcept override
    {
        return FindPrimaryMonitorHandle();
    }

  private:
    engine::shell::ShellStateSource::Subscription m_subscription;
};

/// 透明任务栏功能模块 IFeature 实现：组装 DWM 层、XAML 层、状态机与 Shell 状态订阅，
/// 保证启动失败按逆序完整回滚、子能力异常可平滑降级上报，并支持免重启热更新与开关启停。
class TaskbarTransparencyFeature final : public engine::runtime::IFeature, private TransitionExecutor
{
  public:
    TaskbarTransparencyFeature()
    {
        auto dwm = std::make_unique<DefaultDwmLayer>(&m_transitions);
        auto xaml = std::make_unique<DefaultXamlLayer>(dwm->Controller());
        m_dwmLayer = std::move(dwm);
        m_xamlLayer = std::move(xaml);
        m_shellLayer = std::make_unique<DefaultShellLayer>();
    }

    TaskbarTransparencyFeature(std::unique_ptr<detail::IDwmLayer> dwmLayer,
                               std::unique_ptr<detail::IXamlLayer> xamlLayer,
                               std::unique_ptr<detail::IShellLayer> shellLayer, StateMachineOptions options)
        : m_stateMachine(options), m_dwmLayer(std::move(dwmLayer)), m_xamlLayer(std::move(xamlLayer)),
          m_shellLayer(std::move(shellLayer))
    {
    }

    ~TaskbarTransparencyFeature() noexcept override
    {
        Stop();
    }

    [[nodiscard]] const engine::runtime::FeatureInfo& Info() const noexcept override
    {
        static constexpr engine::runtime::FeatureInfo kInfo{
            .id = "taskbar_transparency",
            .displayName = L"Taskbar Transparency",
            .minBuild = kMinSupportedBuild,
            .maxBuild = 0U,
            .conflictsWith = kConflictsWith,
        };
        return kInfo;
    }

    [[nodiscard]] bool IsEnabledInSettings(const base::config::ConfigStore& config) const override
    {
        return config.Get(contracts::settings::general::kEnabled) &&
               config.Get(contracts::settings::taskbar_transparency::kEnabled);
    }

    [[nodiscard]] HRESULT Start(engine::runtime::FeatureContext& context) override
    {
        if (m_running)
        {
            return S_OK;
        }
        if (!m_dwmLayer || !m_xamlLayer || !m_shellLayer)
        {
            return E_POINTER;
        }

        // 记录已启动的子组件回滚动作；任意阶段失败或抛异常时严格按启动逆序 Stop。
        using RollbackFn = void (TaskbarTransparencyFeature::*)() noexcept;
        std::array<RollbackFn, 4> rollbacks{};
        size_t startedCount = 0U;
        auto rollbackGuard = base::core::MakeScopeExit([&]() noexcept {
            while (startedCount > 0U)
            {
                (this->*rollbacks[--startedCount])();
            }
            m_degradedHr = S_OK;
            m_running = false;
        });

        // 状态机、窗口和 XAML 使用同一份启动快照，避免启动期间重复读配置或得到不同值。
        engine::runtime::MarkStartup(engine::runtime::StartupEvent::TransparencyStart);
        const TransparencySettings settings = LoadSettings(context.Config());
        engine::runtime::MarkStartup(engine::runtime::StartupEvent::TransparencySettingsReady);
        m_stateMachine.Start(settings);
        rollbacks[startedCount++] = &TaskbarTransparencyFeature::StopStateMachine;

        HRESULT degradedHr = S_OK;
        const auto recordDegraded = [&](HRESULT hr) noexcept {
            if (degradedHr == S_OK)
            {
                degradedHr = FAILED(hr) ? hr : E_FAIL;
            }
        };

        HRESULT hr = m_dwmLayer->Start(context, settings);
        if (FAILED(hr))
        {
            context.LogError("DWM layer start failed (hr=0x{:08X}); rolling back started subcomponents",
                             static_cast<DWORD>(hr));
            return hr;
        }
        rollbacks[startedCount++] = &TaskbarTransparencyFeature::StopDwmLayer;
        if (hr == S_FALSE || FAILED(m_dwmLayer->DegradedReason()))
        {
            recordDegraded(m_dwmLayer->DegradedReason());
        }

        engine::runtime::MarkStartup(engine::runtime::StartupEvent::BackgroundStart);
        hr = m_xamlLayer->Start(context, settings);
        if (FAILED(hr))
        {
            context.LogError("XAML layer start failed (hr=0x{:08X}); rolling back started subcomponents",
                             static_cast<DWORD>(hr));
            return hr;
        }
        rollbacks[startedCount++] = &TaskbarTransparencyFeature::StopXamlLayer;
        const bool xamlDegraded = hr == S_FALSE || FAILED(m_xamlLayer->DegradedReason());

        // DWM 备用安装在登录时可能耗时数秒。先让背景规则接收首批 Add，保留原有降级优先级。
        hr = m_dwmLayer->EnableProtection();
        if (FAILED(hr))
        {
            return hr;
        }
        if (hr == S_FALSE)
        {
            recordDegraded(m_dwmLayer->DegradedReason());
        }
        if (xamlDegraded)
        {
            recordDegraded(m_xamlLayer->DegradedReason());
        }

        engine::shell::ShellState initialState;
        hr = m_shellLayer->Start(
            context,
            [this](const engine::shell::ShellState& state, const engine::shell::ShellStateDiff& diff) noexcept {
                OnShellStateChanged(state, diff);
            },
            initialState);
        if (FAILED(hr))
        {
            context.LogError("shell layer start failed (hr=0x{:08X}); rolling back started subcomponents",
                             static_cast<DWORD>(hr));
            return hr;
        }
        rollbacks[startedCount++] = &TaskbarTransparencyFeature::StopShellAndSync;

        const HMONITOR primaryMonitor =
            m_stateMachine.Options().propagateStartSearchToPrimary ? m_shellLayer->PrimaryMonitor() : nullptr;
        (void)m_stateMachine.OnShellStateChanged(initialState, primaryMonitor);
        Sync({}, {}, true, true);

        m_degradedHr = degradedHr;
        m_running = true;
        rollbackGuard.Dismiss();

        if (FAILED(m_degradedHr))
        {
            context.ReportStatus(engine::runtime::FeatureStatus::Degraded, m_degradedHr);
            context.LogWarn("feature started in degraded mode (hr=0x{:08X}, shape={}, transitionMs={})",
                            static_cast<DWORD>(m_degradedHr), static_cast<uint32_t>(settings.shape),
                            settings.transitionMs);
        }
        else
        {
            context.ReportStatus(engine::runtime::FeatureStatus::Running, S_OK);
            context.LogInfo("feature started (shape={}, transitionMs={})", static_cast<uint32_t>(settings.shape),
                            settings.transitionMs);
        }
        return S_OK;
    }

    void Stop() noexcept override
    {
        if (!m_running)
        {
            return;
        }

        // 严格按启动逆序撤销各子组件：Shell 与过渡编排 → XAML（带动画还原）→ DWM → 状态机。
        StopShellAndSync();
        StopXamlLayer();
        StopDwmLayer();
        StopStateMachine();
        m_degradedHr = S_OK;
        m_running = false;
    }

    void OnSettingsChanged(const base::config::ConfigStore& config) override
    {
        const TransparencySettings previous = m_stateMachine.Settings();
        const TransparencySettings settings = LoadSettings(config);
        const auto changes = m_stateMachine.OnSettingsChanged(settings);

        if (!m_running)
        {
            return;
        }

        m_dwmLayer->OnSettingsChanged(settings);
        m_xamlLayer->OnSettingsChanged(settings);
        Sync(changes, {}, HasStructuralSettingsChanged(previous, settings));
    }

  private:
    void StopShellAndSync() noexcept
    {
        m_shellLayer->Stop();
        m_transitions.Stop();
    }

    void StopXamlLayer() noexcept
    {
        m_xamlLayer->Stop();
    }

    void StopDwmLayer() noexcept
    {
        m_dwmLayer->Stop();
    }

    void StopStateMachine() noexcept
    {
        m_stateMachine.Stop();
    }

    void OnShellStateChanged(const engine::shell::ShellState& shellState,
                             const engine::shell::ShellStateDiff& diff) noexcept
    try
    {
        if (!m_running)
        {
            return;
        }
        for (const auto& item : diff.monitors)
        {
            if (item.removed)
            {
                m_transitions.Forget(item.monitor);
                m_xamlLayer->Forget(item.monitor);
            }
        }
        const auto primary =
            m_stateMachine.Options().propagateStartSearchToPrimary ? m_shellLayer->PrimaryMonitor() : nullptr;
        const auto changes = m_stateMachine.OnShellStateChanged(shellState, primary);
        Sync(changes, diff);
    }
    catch (...)
    {
        // 订阅回调边界不允许异常逸出。
    }

    void Sync(std::span<const AppearanceChange> changes, const engine::shell::ShellStateDiff& diff, bool force = false,
              bool initial = false)
    {
        const auto& settings = m_stateMachine.Settings();
        for (const auto& entry : m_stateMachine.CurrentAppearances())
        {
            const auto monitor = entry.monitor;
            if (entry.fullscreen)
            {
                continue;
            }
            const auto item = std::ranges::find(diff.monitors, monitor, &engine::shell::MonitorShellDiff::monitor);
            const bool created = (item != diff.monitors.end() && item->added) ||
                                 std::ranges::find(diff.taskbarMonitors, monitor) != diff.taskbarMonitors.end();
            const bool changed = std::ranges::find(changes, monitor, &AppearanceChange::monitor) != changes.end();
            // 全屏期间可能只改变分割线、几何或显示环境，材质相同也要在退出时重新应用。
            const bool resumed = item != diff.monitors.end() && item->fullscreenChanged;
            if (force || changed || created || resumed)
            {
                const bool snap = initial || created || resumed || diff.displayChanged || !m_xamlLayer->IsStarted();
                LARGE_INTEGER start{};
                if (diff.zoomEventTicks && changed && item != diff.monitors.end() && item->maximizedChanged &&
                    entry.state == contracts::settings::TaskbarState::Maximized)
                {
                    ::QueryPerformanceCounter(&start);
                }
                m_transitions.Change(monitor, {entry.shape, entry.effect}, snap ? 0U : settings.transitionMs);
                // 切换已发起再检查采集开关，避免日志和内核调用进入计时区间。
                if (start.QuadPart &&
                    wil::unique_handle{::OpenEventW(SYNCHRONIZE, FALSE, contracts::ids::kPerfTraceEvent)})
                {
                    GP_LOG_INFO("perf", "pid={} zoomQpc={} changeQpc={}", ::GetCurrentProcessId(), diff.zoomEventTicks,
                                start.QuadPart);
                }
            }
            else if (created || diff.displayChanged || diff.themeChanged)
            {
                m_transitions.Refresh(monitor, !created && !diff.displayChanged);
            }
        }
    }

    void ClearRegion(HMONITOR monitor) override
    {
        (void)m_dwmLayer->ClearRegion(monitor);
    }

    void ApplyDwm(HMONITOR monitor, VisualTarget target) override
    {
        (void)m_dwmLayer->Apply(monitor, target);
    }

    void ApplyXaml(HMONITOR monitor, VisualTarget target, Phase phase, uint32_t durationMs,
                   Completion completed) override
    {
        const auto hr = m_xamlLayer->SetAppearance(monitor, target.shape, target.effect,
                                                   m_stateMachine.Settings().capsule, {durationMs}, phase, completed);
        if (FAILED(hr) && completed)
        {
            completed();
        }
    }

    // 声明顺序决定析构逆序：先销毁 Shell → XAML → DWM → TransitionCoordinator → StateMachine。
    TransparencyStateMachine m_stateMachine;
    TransitionCoordinator m_transitions{*this};
    std::unique_ptr<detail::IDwmLayer> m_dwmLayer;
    std::unique_ptr<detail::IXamlLayer> m_xamlLayer;
    std::unique_ptr<detail::IShellLayer> m_shellLayer;
    HRESULT m_degradedHr = S_OK;
    bool m_running = false;
};

} // namespace

std::unique_ptr<engine::runtime::IFeature> CreateTaskbarTransparencyFeature()
{
    return std::make_unique<TaskbarTransparencyFeature>();
}

namespace detail
{

std::unique_ptr<engine::runtime::IFeature> CreateTaskbarTransparencyFeatureForTest(
    std::unique_ptr<IDwmLayer> dwmLayer, std::unique_ptr<IXamlLayer> xamlLayer, std::unique_ptr<IShellLayer> shellLayer,
    StateMachineOptions options)
{
    return std::make_unique<TaskbarTransparencyFeature>(std::move(dwmLayer), std::move(xamlLayer),
                                                        std::move(shellLayer), options);
}

} // namespace detail

} // namespace gp::features::taskbar_transparency
