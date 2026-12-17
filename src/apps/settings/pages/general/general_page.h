#pragma once

// 通用设置页：总开关、开机自启、语言、日志级别、早期加载状态与管理员修复、安全模式状态与退出/重启资源管理器。

#include <gp/base/config/config_store.h>
#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/services/registration/registration.h>
#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/controls/combo_box.h>
#include <gp/ui/framework/controls/info_bar.h>
#include <gp/ui/framework/controls/settings_card.h>
#include <gp/ui/framework/controls/toggle_switch.h>

#include "app_context.h"
#include "page.h"
#include "shared_state_reader.h"

#include <cstdint>
#include <functional>
#include <string_view>

namespace gp::apps::settings
{

struct SafeModeStatus
{
    bool active = false;
    contracts::ipc::SafeModeReason reason = contracts::ipc::SafeModeReason::None;
    uint32_t consecutiveFailures = 0U;
    bool forceSafeMode = false;
};

/// 综合共享状态与配置存储判定当前是否处于安全模式及其原因（不依赖 engine 模块）。
[[nodiscard]] SafeModeStatus EvaluateSafeModeStatus(const base::config::ConfigStore& store,
                                                    const SharedStateSnapshot& snapshot) noexcept;

/// 清零崩溃计数（Runtime.ConsecutiveFailures = 0）、关闭 ForceSafeMode 并递增配置 Revision。
[[nodiscard]] HRESULT ClearSafeModeFlags(base::config::ConfigStore& store) noexcept;

/// 以管理员身份运行 GlassPill.exe /register 并等待其退出，返回子进程退出码。
[[nodiscard]] gp::Result<DWORD> RunElevatedHostRegister(std::wstring_view hostExePath, HWND ownerHwnd) noexcept;

/// 通过 Windows Restart Manager（必要时回退至重新拉起 explorer.exe）重启当前会话资源管理器。
[[nodiscard]] HRESULT RestartExplorer() noexcept;

class GeneralPage final : public IPage
{
  public:
    using RegistrationQuery = std::function<gp::Result<services::registration::RegistrationStatus>()>;
    explicit GeneralPage(AppContext& context, RegistrationQuery queryRegistration = {}) noexcept;

    [[nodiscard]] std::wstring Title() const override;
    [[nodiscard]] std::wstring Icon() const override;
    void BuildContent(ui::framework::Element& root) override;
    void OnShown() override;

  private:
    void RefreshFromSystem() noexcept;
    void RefreshRegistrationStatus() noexcept;
    void RefreshSafeModeStatus() noexcept;
    void HandleRepairRegistration() noexcept;
    void HandleExitSafeMode() noexcept;
    void HandleRestartExplorer() noexcept;

    AppContext& m_context;
    RegistrationQuery m_queryRegistration;
    SharedStateReader m_stateReader;
    bool m_syncing = false;

    ui::framework::InfoBar* m_feedbackBar = nullptr;
    ui::framework::ToggleSwitch* m_enabledToggle = nullptr;
    ui::framework::ToggleSwitch* m_autostartToggle = nullptr;
    ui::framework::ComboBox* m_languageCombo = nullptr;
    ui::framework::ComboBox* m_logLevelCombo = nullptr;

    ui::framework::InfoBar* m_registrationBar = nullptr;
    ui::framework::SettingsCard* m_registrationCard = nullptr;
    ui::framework::Button* m_repairButton = nullptr;

    ui::framework::InfoBar* m_safeModeBar = nullptr;
    ui::framework::SettingsCard* m_safeModeCard = nullptr;
    ui::framework::Button* m_exitSafeModeButton = nullptr;
    ui::framework::Button* m_restartExplorerButton = nullptr;
};

} // namespace gp::apps::settings
