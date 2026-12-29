#pragma once

// 透明任务栏设置页支持动态预览、
// 多状态独立覆盖、50ms 拖动写入节流以及外部注册表修改 ConfigWatcher 实时同步。

#include <gp/base/config/watcher.h>
#include <gp/base/core/win32.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/ui/framework/controls/color_picker.h>
#include <gp/ui/framework/controls/effect_preview.h>
#include <gp/ui/framework/controls/info_bar.h>
#include <gp/ui/framework/controls/radio_buttons.h>
#include <gp/ui/framework/controls/settings_expander.h>
#include <gp/ui/framework/controls/slider.h>
#include <gp/ui/framework/controls/text_block.h>
#include <gp/ui/framework/controls/toggle_switch.h>
#include <gp/ui/framework/element.h>

#include "app_context.h"
#include "page.h"
#include "taskbar_transparency_vm.h"

#include <array>

namespace gp::apps::settings
{

class TaskbarTransparencyPage final : public IPage
{
  public:
    explicit TaskbarTransparencyPage(AppContext& context) noexcept;
    ~TaskbarTransparencyPage() override;

    [[nodiscard]] std::wstring Title() const override;
    [[nodiscard]] std::wstring Icon() const override;
    void BuildContent(ui::framework::Element& root) override;
    void OnShown() override;
    void OnHidden() override;

    [[nodiscard]] const TaskbarTransparencyViewModel& ViewModel() const noexcept
    {
        return m_vm;
    }

  private:
    struct StateSectionControls
    {
        ui::framework::SettingsExpander* expander = nullptr;
        ui::framework::ToggleSwitch* overrideToggle = nullptr;
        ui::framework::TextBlock* sameAsDesktopText = nullptr;
        ui::framework::StackPanel* overridePanel = nullptr;
        ui::framework::RadioButtons* effectRadios = nullptr;
        ui::framework::ColorPicker* colorPicker = nullptr;
    };

    void SyncControlsFromViewModel() noexcept;
    void UpdateStatePresentation(contracts::settings::TaskbarState state);
    void UpdatePreview() noexcept;
    void ArmThrottleTimer() noexcept;
    void CancelThrottleTimer() noexcept;
    void StartConfigWatcher() noexcept;
    void StopConfigWatcher() noexcept;
    void HandleExternalConfigChanged() noexcept;

    static LRESULT CALLBACK NotifyWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) noexcept;

    AppContext& m_context;
    TaskbarTransparencyViewModel m_vm;
    base::config::ConfigWatcher m_watcher;
    HWND m_notifyHwnd = nullptr;
    bool m_syncing = false;

    ui::framework::InfoBar* m_feedbackBar = nullptr;
    ui::framework::ToggleSwitch* m_enabledToggle = nullptr;
    ui::framework::EffectPreview* m_preview = nullptr;

    std::array<StateSectionControls, contracts::settings::kTaskbarStateCount> m_stateControls{};

    ui::framework::ToggleSwitch* m_hideBorderToggle = nullptr;
    ui::framework::ToggleSwitch* m_applySecondaryToggle = nullptr;
    ui::framework::Slider* m_transitionSlider = nullptr;
    ui::framework::TextBlock* m_transitionValue = nullptr;
};

} // namespace gp::apps::settings
