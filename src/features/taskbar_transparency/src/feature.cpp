#include <gp/contracts/settings/general.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/engine/runtime/feature.h>
#include <gp/engine/runtime/feature_context.h>
#include <gp/features/taskbar_transparency/factory.h>

#include "accent_controller.h"
#include "settings_model.h"
#include "state_machine.h"
#include "xaml_background.h"

#include <array>
#include <memory>
#include <string_view>

namespace gp::features::taskbar_transparency
{
namespace
{

constexpr uint32_t kMinSupportedBuild = 22621U;
constexpr std::array<std::string_view, 1> kConflictsWith = {"taskbar_classic"};

/// 透明任务栏功能模块 IFeature 实现：组装 DWM 层、XAML 层与状态机子组件。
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

        // 按启动逆序撤销各子组件，确保系统修改完整还原。
        m_xamlBackground.Stop();
        m_accentController.Stop();
        m_stateMachine.Stop();
        m_running = false;
    }

    void OnSettingsChanged(const base::config::ConfigStore& config) override
    {
        const TransparencySettings settings = LoadSettings(config);
        m_stateMachine.OnSettingsChanged(settings);
        m_accentController.OnSettingsChanged(settings);
        m_xamlBackground.OnSettingsChanged(settings);
    }

  private:
    StateMachine m_stateMachine;
    AccentController m_accentController;
    XamlBackground m_xamlBackground{m_accentController};
    bool m_running = false;
};

} // namespace

std::unique_ptr<engine::runtime::IFeature> CreateTaskbarTransparencyFeature()
{
    return std::make_unique<TaskbarTransparencyFeature>();
}

} // namespace gp::features::taskbar_transparency
