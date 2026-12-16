#include <gp/contracts/settings/general.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/engine/runtime/feature.h>
#include <gp/engine/runtime/feature_context.h>
#include <gp/engine/shell/monitor.h>
#include <gp/engine/shell/shell_state.h>
#include <gp/engine/shell/taskbar_locator.h>
#include <gp/engine/xaml/animation.h>
#include <gp/features/taskbar_transparency/factory.h>

#include "accent_controller.h"
#include "settings_model.h"
#include "state_machine.h"
#include "transition_coordinator.h"
#include "xaml_background.h"

#include <algorithm>
#include <array>
#include <memory>
#include <span>
#include <string_view>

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

[[nodiscard]] bool HasStructuralSettingsChanged(const TransparencySettings& a, const TransparencySettings& b) noexcept
{
    if (a.applyToSecondary != b.applyToSecondary || a.hideBorder != b.hideBorder)
    {
        return true;
    }
    return a.capsule != b.capsule || a.transitionMs != b.transitionMs;
}

/// 透明任务栏功能模块 IFeature 实现：组装 DWM 层、XAML 层、状态机与 Shell 状态订阅。
class TaskbarTransparencyFeature final : public engine::runtime::IFeature, private TransitionExecutor
{
  public:
    TaskbarTransparencyFeature() = default;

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

        const TransparencySettings settings = LoadSettings(context.Config());
        m_stateMachine.Start(settings);

        HRESULT hr = m_accentController.Start(context);
        if (FAILED(hr))
        {
            m_stateMachine.Stop();
            return hr;
        }

        hr = m_xamlBackground.Start(context);
        if (FAILED(hr))
        {
            m_accentController.Stop();
            m_stateMachine.Stop();
            return hr;
        }

        m_running = true;

        if (auto* shellSource = context.Services().Get<engine::shell::ShellStateSource>(); shellSource != nullptr)
        {
            m_shellSubscription = shellSource->Subscribe(
                [this](const engine::shell::ShellState& state, const engine::shell::ShellStateDiff& diff) noexcept {
                    OnShellStateChanged(state, diff);
                });
            if (m_shellSubscription)
            {
                const HMONITOR primaryMonitor =
                    m_stateMachine.Options().propagateStartSearchToPrimary ? FindPrimaryMonitorHandle() : nullptr;
                (void)m_stateMachine.OnShellStateChanged(shellSource->Current(), primaryMonitor);
            }
            else
            {
                context.LogWarn("shell state subscription unavailable; keeping static Desktop appearance");
            }
        }

        if (!m_shellSubscription)
        {
            engine::shell::ShellState desktop;
            for (const auto& monitor : engine::shell::EnumerateMonitors())
            {
                desktop.monitors.push_back({monitor.handle});
            }
            (void)m_stateMachine.OnShellStateChanged(desktop);
        }
        Sync({}, {}, true, true);

        context.LogInfo("feature started (shape={}, transitionMs={})", static_cast<uint32_t>(settings.shape),
                        settings.transitionMs);
        return S_OK;
    }

    void Stop() noexcept override
    {
        if (!m_running)
        {
            return;
        }

        // 先退订 Shell 状态事件，再按启动逆序撤销各子组件，确保系统修改完整还原。
        m_shellSubscription.reset();
        m_transitions.Stop();
        m_xamlBackground.Stop();
        m_accentController.Stop();
        m_stateMachine.Stop();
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

        m_accentController.OnSettingsChanged(settings);
        m_xamlBackground.OnSettingsChanged(settings);
        Sync(changes, {}, HasStructuralSettingsChanged(previous, settings));
    }

  private:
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
                m_xamlBackground.Forget(item.monitor);
            }
        }
        const auto primary =
            m_stateMachine.Options().propagateStartSearchToPrimary ? FindPrimaryMonitorHandle() : nullptr;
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
            const auto item = std::ranges::find(diff.monitors, monitor, &engine::shell::MonitorShellDiff::monitor);
            const bool created = (item != diff.monitors.end() && item->added) ||
                                 std::ranges::find(diff.taskbarMonitors, monitor) != diff.taskbarMonitors.end();
            const bool changed = std::ranges::find(changes, monitor, &AppearanceChange::monitor) != changes.end();
            if (!entry.fullscreen && (force || changed || created))
            {
                const bool snap = initial || created || diff.displayChanged || !m_xamlBackground.IsStarted();
                m_transitions.Change(monitor, {entry.shape, entry.effect}, snap ? 0U : settings.transitionMs);
            }
            else if (created || diff.displayChanged || diff.themeChanged)
            {
                m_transitions.Refresh(monitor, !created && !diff.displayChanged);
            }
        }
    }

    void ClearRegion(HMONITOR monitor) override
    {
        for (const auto& bar : engine::shell::EnumerateTaskbars())
        {
            if (bar.monitor == monitor)
            {
                (void)m_accentController.UpdateRegion(bar.hwnd, {}, 0);
            }
        }
    }

    void ApplyDwm(HMONITOR monitor, VisualTarget target) override
    {
        for (const auto& bar : engine::shell::EnumerateTaskbars())
        {
            if (bar.monitor == monitor)
            {
                (void)m_accentController.Apply(bar.hwnd, target.shape, target.effect, {});
            }
        }
    }

    void ApplyXaml(HMONITOR monitor, VisualTarget target, Phase phase, uint32_t durationMs,
                   Completion completed) override
    {
        const auto hr = m_xamlBackground.SetAppearance(
            monitor, target.shape, target.effect, m_stateMachine.Settings().capsule, {durationMs}, phase, completed);
        if (FAILED(hr) && completed)
        {
            completed();
        }
    }

    TransparencyStateMachine m_stateMachine;
    TransitionCoordinator m_transitions{*this};
    AccentController m_accentController{&m_transitions};
    XamlBackground m_xamlBackground{m_accentController};
    engine::shell::ShellStateSource::Subscription m_shellSubscription;
    bool m_running = false;
};

} // namespace

std::unique_ptr<engine::runtime::IFeature> CreateTaskbarTransparencyFeature()
{
    return std::make_unique<TaskbarTransparencyFeature>();
}

} // namespace gp::features::taskbar_transparency
