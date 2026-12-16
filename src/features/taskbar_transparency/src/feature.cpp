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
#include "xaml_background.h"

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

/// 透明任务栏功能模块 IFeature 实现：组装 DWM 层、XAML 层、状态机与 Shell 状态订阅。
class TaskbarTransparencyFeature final : public engine::runtime::IFeature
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
                [this](const engine::shell::ShellState& state, const engine::shell::ShellStateDiff&) noexcept {
                    OnShellStateChanged(state);
                });
            if (m_shellSubscription)
            {
                const HMONITOR primaryMonitor =
                    m_stateMachine.Options().propagateStartSearchToPrimary ? FindPrimaryMonitorHandle() : nullptr;
                (void)m_stateMachine.OnShellStateChanged(shellSource->Current(), primaryMonitor);
                SyncTrackedMonitors(settings);
            }
            else
            {
                context.LogWarn("shell state subscription unavailable; keeping static Desktop appearance");
            }
        }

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

        // 未接入 ShellStateSource 时退回直接刷新子组件的静态桌面外观。
        if (!m_shellSubscription)
        {
            m_accentController.OnSettingsChanged(settings);
            m_xamlBackground.OnSettingsChanged(settings);
            return;
        }

        // 副屏开关、顶部分割线、胶囊尺寸或动画时长变更时先刷新子组件全局参数，
        // 再把状态机记录的各显示器生效外观同步回去，避免非 Desktop 显示器被重置。
        const bool structuralChanged = previous.applyToSecondary != settings.applyToSecondary ||
                                       previous.hideBorder != settings.hideBorder ||
                                       previous.capsule != settings.capsule ||
                                       previous.transitionMs != settings.transitionMs;
        if (structuralChanged)
        {
            m_accentController.OnSettingsChanged(settings);
            m_xamlBackground.OnSettingsChanged(settings);
            SyncTrackedMonitors(settings);
            return;
        }

        ApplyChanges(changes, settings);
    }

  private:
    void OnShellStateChanged(const engine::shell::ShellState& shellState) noexcept
    {
        try
        {
            if (!m_running)
            {
                return;
            }

            const HMONITOR primaryMonitor =
                m_stateMachine.Options().propagateStartSearchToPrimary ? FindPrimaryMonitorHandle() : nullptr;
            const auto changes = m_stateMachine.OnShellStateChanged(shellState, primaryMonitor);
            ApplyChanges(changes, m_stateMachine.Settings());
        }
        catch (...)
        {
            // 订阅回调边界不允许异常逸出。
        }
    }

    void ApplyChanges(std::span<const AppearanceChange> changes, const TransparencySettings& settings) noexcept
    {
        for (const AppearanceChange& change : changes)
        {
            ApplyMonitorAppearance(change.monitor, change.toShape, change.toEffect, settings);
        }
    }

    void SyncTrackedMonitors(const TransparencySettings& settings) noexcept
    {
        try
        {
            for (const MonitorAppearance& entry : m_stateMachine.CurrentAppearances())
            {
                if (!entry.fullscreen)
                {
                    ApplyMonitorAppearance(entry.monitor, entry.shape, entry.effect, settings);
                }
            }
        }
        catch (...)
        {
            // 同步遍历异常时保持现状，不向事件源边界抛异常。
        }
    }

    void ApplyMonitorAppearance(HMONITOR monitor, contracts::settings::TaskbarShape shape,
                                engine::dwm::WindowEffect effect, const TransparencySettings& settings) noexcept
    {
        if (monitor == nullptr)
        {
            return;
        }

        bool accentUpdated = false;
        if (m_xamlBackground.IsStarted())
        {
            const engine::xaml::TransitionSpec transition{settings.transitionMs};
            if (SUCCEEDED(m_xamlBackground.SetAppearance(monitor, shape, effect, settings.capsule, transition)))
            {
                // XamlBackground::SetAppearance 内部已携带最新胶囊物理矩形同步调用 AccentController::Apply。
                accentUpdated = true;
            }
        }

        if (!accentUpdated && m_accentController.IsStarted())
        {
            for (const auto& taskbar : engine::shell::EnumerateTaskbars())
            {
                if (taskbar.monitor == monitor)
                {
                    (void)m_accentController.Apply(taskbar.hwnd, shape, effect, {});
                }
            }
        }
    }

    TransparencyStateMachine m_stateMachine;
    AccentController m_accentController;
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
