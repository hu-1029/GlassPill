#include "general_page.h"

#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/base/os/paths.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/settings/general.h>
#include <gp/services/autostart/autostart.h>
#include <gp/services/registration/lifecycle.h>
#include <gp/services/registration/registration.h>
#include <gp/ui/framework/controls/settings_card.h>
#include <gp/ui/framework/controls/text_block.h>
#include <gp/ui/framework/i18n.h>
#include <gp/ui/framework/metrics.h>

#include <wil/resource.h>

#include <restartmanager.h>
#include <shellapi.h>
#include <string>
#include <utility>
#include <vector>

namespace gp::apps::settings
{

namespace
{

namespace general = contracts::settings::general;
using contracts::ipc::EngineStatus;
using contracts::ipc::SafeModeReason;
using contracts::settings::LogLevel;
using contracts::settings::UiLanguage;
using ui::framework::Button;
using ui::framework::ButtonStyle;
using ui::framework::ComboBox;
using ui::framework::Element;
using ui::framework::InfoBar;
using ui::framework::Orientation;
using ui::framework::SettingsCard;
using ui::framework::Severity;
using ui::framework::StackPanel;
using ui::framework::TextBlock;
using ui::framework::TextLevel;
using ui::framework::ToggleSwitch;
using ui::framework::Tr;
using namespace ui::framework::metrics;

void SetStatus(InfoBar& bar, SettingsCard& card, Severity severity, std::wstring message)
{
    bar.SetMessage(severity, message);
    card.SetDescription(std::move(message));
}

[[nodiscard]] std::wstring ResolveSiblingPath(std::wstring_view fileName) noexcept
{
    const auto dirRes = base::os::GetModuleDirectory(nullptr);
    if (dirRes.Failed())
    {
        return {};
    }
    return base::os::JoinPath(dirRes.Value(), fileName);
}

[[nodiscard]] bool FileExists(const std::wstring& path) noexcept
{
    if (path.empty())
    {
        return false;
    }
    const DWORD attrs = ::GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0U;
}

[[nodiscard]] HRESULT LaunchExplorerProcess() noexcept
{
    wchar_t winDir[MAX_PATH] = {};
    const UINT len = ::GetWindowsDirectoryW(winDir, MAX_PATH);
    std::wstring explorerPath =
        (len > 0U && len < MAX_PATH) ? base::os::JoinPath(winDir, L"explorer.exe") : std::wstring(L"explorer.exe");

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (::CreateProcessW(explorerPath.c_str(), nullptr, nullptr, nullptr, FALSE, 0U, nullptr, nullptr, &si, &pi) ==
        FALSE)
    {
        return base::core::HResultFromLastError();
    }
    ::CloseHandle(pi.hThread);
    ::CloseHandle(pi.hProcess);
    return S_OK;
}

} // namespace

SafeModeStatus EvaluateSafeModeStatus(const base::config::ConfigStore& store,
                                      const SharedStateSnapshot& snapshot) noexcept
{
    SafeModeStatus status;
    status.consecutiveFailures = store.Get(kConsecutiveFailuresSetting);
    status.forceSafeMode = store.Get(general::kForceSafeMode);

    if (snapshot.available && snapshot.engine.status == EngineStatus::SafeMode)
    {
        status.active = true;
        status.reason = snapshot.engine.safeModeReason;
        if (status.reason != SafeModeReason::None)
        {
            return status;
        }
    }

    if (status.consecutiveFailures >= kSafeModeCrashThreshold)
    {
        status.active = true;
        status.reason = SafeModeReason::CrashLoop;
        return status;
    }

    if (status.forceSafeMode)
    {
        status.active = true;
        status.reason = SafeModeReason::UserForced;
        return status;
    }

    return status;
}

HRESULT ClearSafeModeFlags(base::config::ConfigStore& store) noexcept
{
    const HRESULT hrFailures = store.Set(kConsecutiveFailuresSetting, 0U);
    if (FAILED(hrFailures))
    {
        return hrFailures;
    }
    const HRESULT hrForce = store.Set(general::kForceSafeMode, false);
    if (FAILED(hrForce))
    {
        return hrForce;
    }
    const auto request = store.Get(general::kSafeModeExitRequest);
    const HRESULT hrRequest = store.Set(general::kSafeModeExitRequest, request + 1U);
    return FAILED(hrRequest) ? hrRequest : store.BumpRevision();
}

gp::Result<DWORD> RunElevatedHostRegister(std::wstring_view hostExePath, HWND ownerHwnd) noexcept
{
    if (hostExePath.empty())
    {
        return gp::Fail(E_INVALIDARG);
    }

    try
    {
        const std::wstring exe(hostExePath);
        if (!FileExists(exe))
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
        }

        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.hwnd = ownerHwnd;
        sei.lpVerb = L"runas";
        sei.lpFile = exe.c_str();
        sei.lpParameters = L"/register";
        sei.nShow = SW_HIDE;

        if (::ShellExecuteExW(&sei) == FALSE)
        {
            return gp::Fail(base::core::HResultFromLastError());
        }

        wil::unique_handle childProcess(sei.hProcess);
        if (!childProcess)
        {
            return gp::Ok(0UL);
        }

        const DWORD waitResult = ::WaitForSingleObject(childProcess.get(), 30000U);
        if (waitResult != WAIT_OBJECT_0)
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        }

        DWORD exitCode = 1U;
        if (::GetExitCodeProcess(childProcess.get(), &exitCode) == FALSE)
        {
            return gp::Fail(base::core::HResultFromLastError());
        }
        return gp::Ok(exitCode);
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

HRESULT RestartExplorer() noexcept
{
    const HWND shellWnd = ::GetShellWindow();
    if (shellWnd == nullptr)
    {
        return LaunchExplorerProcess();
    }

    DWORD explorerPid = 0U;
    (void)::GetWindowThreadProcessId(shellWnd, &explorerPid);
    if (explorerPid == 0U)
    {
        return LaunchExplorerProcess();
    }

    wil::unique_handle process(
        ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE, FALSE, explorerPid));
    if (!process)
    {
        return base::core::HResultFromLastError();
    }

    FILETIME creationTime{};
    FILETIME exitTime{};
    FILETIME kernelTime{};
    FILETIME userTime{};
    const bool hasTimes = ::GetProcessTimes(process.get(), &creationTime, &exitTime, &kernelTime, &userTime) != FALSE;

    // 优先使用 Windows Restart Manager 优雅关闭并重启 explorer.exe，避免丢失托盘状态。
    if (hasTimes)
    {
        DWORD session = 0U;
        wchar_t sessionKey[CCH_RM_SESSION_KEY + 1U] = {};
        if (::RmStartSession(&session, 0U, sessionKey) == ERROR_SUCCESS)
        {
            GP_SCOPE_EXIT
            {
                (void)::RmEndSession(session);
            };

            RM_UNIQUE_PROCESS uniqueProc{};
            uniqueProc.dwProcessId = explorerPid;
            uniqueProc.ProcessStartTime = creationTime;

            if (::RmRegisterResources(session, 0U, nullptr, 1U, &uniqueProc, 0U, nullptr) == ERROR_SUCCESS)
            {
                const DWORD shutErr = ::RmShutdown(session, RmForceShutdown, nullptr);
                if (shutErr == ERROR_SUCCESS || shutErr == ERROR_FAIL_NOACTION_REBOOT)
                {
                    const DWORD restartErr = ::RmRestart(session, 0U, nullptr);
                    if (restartErr == ERROR_SUCCESS)
                    {
                        return S_OK;
                    }
                    // 关闭成功但自动重启失败时，兜底显式拉起 explorer.exe。
                    return LaunchExplorerProcess();
                }
            }
        }
    }

    // Restart Manager 不可用时回退：结束现有 explorer 并重新启动。
    if (::TerminateProcess(process.get(), 0U) == FALSE)
    {
        return base::core::HResultFromLastError();
    }
    (void)::WaitForSingleObject(process.get(), 5000U);
    return LaunchExplorerProcess();
}

GeneralPage::GeneralPage(AppContext& context, RegistrationQuery queryRegistration) noexcept
    : m_context(context), m_queryRegistration(std::move(queryRegistration))
{
}

std::wstring GeneralPage::Title() const
{
    return Tr("settings.nav.general");
}

std::wstring GeneralPage::Icon() const
{
    return L"\uE713";
}

void GeneralPage::BuildContent(Element& root)
{
    AddChildElement<TextBlock>(root, Tr("settings.general.title"), TextLevel::Title);

    m_feedbackBar = &AddChildElement<InfoBar>(root, Severity::Info, L"");
    m_feedbackBar->SetVisible(false);

    // 1. 总开关（General.Enabled）
    auto& enabledCard = AddChildElement<SettingsCard>(root, L"\uE7E8", Tr("settings.general.master_switch.title"),
                                                      Tr("settings.general.master_switch.desc"));
    m_enabledToggle = &AddChildElement<ToggleSwitch>(enabledCard, L"", true);
    m_enabledToggle->SetAccessibleName(Tr("settings.general.master_switch.title"));
    m_enabledToggle->onChanged = [this](bool checked) {
        if (m_syncing || m_context.configStore == nullptr)
        {
            return;
        }
        if (SUCCEEDED(m_context.configStore->Set(general::kEnabled, checked)))
        {
            (void)m_context.configStore->BumpRevision();
        }
    };

    // 2. 开机自启（services/autostart）
    auto& autostartCard = AddChildElement<SettingsCard>(root, L"\uE7FC", Tr("settings.general.autostart.title"),
                                                        Tr("settings.general.autostart.desc"));
    m_autostartToggle = &AddChildElement<ToggleSwitch>(autostartCard, L"", false);
    m_autostartToggle->SetAccessibleName(Tr("settings.general.autostart.title"));
    m_autostartToggle->onChanged = [this](bool checked) {
        if (m_syncing || !m_context.interactive)
        {
            return;
        }
        HRESULT hr = S_OK;
        if (checked)
        {
            services::autostart::AutostartOptions options;
            options.exePath = ResolveSiblingPath(contracts::ids::kHostExeName);
            hr = services::autostart::EnableAutostart(options);
        }
        else
        {
            hr = services::autostart::DisableAutostart();
        }
        if (FAILED(hr))
        {
            GP_LOG_WARN("settings", "failed to update autostart (checked={}): hr=0x{:08X}", checked,
                        static_cast<uint32_t>(hr));
            m_syncing = true;
            m_autostartToggle->SetChecked(!checked);
            m_syncing = false;
            m_feedbackBar->SetMessage(Severity::Error, Tr("settings.general.autostart.failed"));
            m_feedbackBar->SetVisible(true);
        }
    };

    // 3. 界面语言（General.Language）
    auto& languageCard = AddChildElement<SettingsCard>(root, L"\uF2B7", Tr("settings.general.language.title"),
                                                       Tr("settings.general.language.desc"));
    std::vector<std::wstring> languageItems = {
        Tr("settings.general.language.auto"),
        Tr("settings.general.language.zh_cn"),
        Tr("settings.general.language.en_us"),
    };
    m_languageCombo = &AddChildElement<ComboBox>(languageCard, std::move(languageItems));
    m_languageCombo->SetAccessibleName(Tr("settings.general.language.title"));
    m_languageCombo->onChanged = [this](size_t index) {
        if (m_syncing || m_context.configStore == nullptr || index > static_cast<size_t>(UiLanguage::EnUS))
        {
            return;
        }
        const auto lang = static_cast<UiLanguage>(index);
        if (SUCCEEDED(m_context.configStore->Set(general::kLanguage, lang)))
        {
            (void)m_context.configStore->BumpRevision();
            ui::framework::I18n::Global().ApplyConfigLanguage(*m_context.configStore);
            m_feedbackBar->SetMessage(Severity::Info, Tr("settings.general.language.applied"));
            m_feedbackBar->SetVisible(true);
            if (m_context.onLanguageChanged)
            {
                m_context.onLanguageChanged();
            }
        }
    };

    // 4. 日志级别（General.LogLevel）
    auto& logLevelCard = AddChildElement<SettingsCard>(root, L"\uE9F5", Tr("settings.general.log_level.title"),
                                                       Tr("settings.general.log_level.desc"));
    std::vector<std::wstring> logLevelItems;
    logLevelItems.reserve(7U);
    logLevelItems.push_back(Tr("settings.general.log_level.trace"));
    logLevelItems.push_back(Tr("settings.general.log_level.debug"));
    logLevelItems.push_back(Tr("settings.general.log_level.info"));
    logLevelItems.push_back(Tr("settings.general.log_level.warn"));
    logLevelItems.push_back(Tr("settings.general.log_level.error"));
    logLevelItems.push_back(Tr("settings.general.log_level.fatal"));
    logLevelItems.push_back(Tr("settings.general.log_level.off"));
    m_logLevelCombo = &AddChildElement<ComboBox>(logLevelCard, std::move(logLevelItems));
    m_logLevelCombo->SetAccessibleName(Tr("settings.general.log_level.title"));
    m_logLevelCombo->onChanged = [this](size_t index) {
        if (m_syncing || m_context.configStore == nullptr || index > static_cast<size_t>(LogLevel::Off))
        {
            return;
        }
        const auto level = static_cast<LogLevel>(index);
        if (SUCCEEDED(m_context.configStore->Set(general::kLogLevel, level)))
        {
            (void)m_context.configStore->BumpRevision();
            base::log::SetMinLevel(static_cast<base::log::LogLevel>(index));
        }
    };

    // 5. 早期加载注册状态 + 管理员修复
    AddChildElement<TextBlock>(root, Tr("settings.general.early_load.title"), TextLevel::Subtitle);
    m_registrationBar = &AddChildElement<InfoBar>(root, Severity::Info, L"");
    m_registrationCard = &AddChildElement<SettingsCard>(root, L"\uE90F", Tr("settings.general.early_load.title"));
    m_repairButton =
        &AddChildElement<Button>(*m_registrationCard, Tr("settings.general.early_load.repair"), ButtonStyle::Accent);
    m_repairButton->onClick = [this] { HandleRepairRegistration(); };

    // 6. 安全模式状态 + 退出安全模式 + 立即重启资源管理器
    AddChildElement<TextBlock>(root, Tr("settings.general.safe_mode.title"), TextLevel::Subtitle);
    m_safeModeBar = &AddChildElement<InfoBar>(root, Severity::Info, L"");
    m_safeModeCard = &AddChildElement<SettingsCard>(root, L"\uE7BA", Tr("settings.general.safe_mode.title"));
    auto& safeActions = AddChildElement<StackPanel>(*m_safeModeCard, Orientation::Horizontal, kGap);
    m_exitSafeModeButton = &AddChildElement<Button>(safeActions, Tr("settings.general.safe_mode.exit"));
    m_exitSafeModeButton->onClick = [this] { HandleExitSafeMode(); };
    m_restartExplorerButton =
        &AddChildElement<Button>(safeActions, Tr("settings.common.restart_explorer"), ButtonStyle::Accent);
    m_restartExplorerButton->onClick = [this] { HandleRestartExplorer(); };
}

void GeneralPage::OnShown()
{
    RefreshFromSystem();
}

void GeneralPage::RefreshFromSystem() noexcept
{
    m_syncing = true;
    GP_SCOPE_EXIT
    {
        m_syncing = false;
    };

    if (m_context.configStore != nullptr)
    {
        if (m_enabledToggle != nullptr)
        {
            m_enabledToggle->SetChecked(m_context.configStore->Get(general::kEnabled));
        }
        if (m_languageCombo != nullptr)
        {
            const auto lang = m_context.configStore->Get(general::kLanguage);
            (void)m_languageCombo->Select(static_cast<size_t>(lang));
        }
        if (m_logLevelCombo != nullptr)
        {
            const auto level = m_context.configStore->Get(general::kLogLevel);
            (void)m_logLevelCombo->Select(static_cast<size_t>(level));
        }
    }

    if (m_autostartToggle != nullptr && m_context.interactive)
    {
        const std::wstring hostExePath = ResolveSiblingPath(contracts::ids::kHostExeName);
        if (!hostExePath.empty())
        {
            const auto autostartRes = services::autostart::IsAutostartEnabled(hostExePath);
            m_autostartToggle->SetChecked(autostartRes.Ok() && autostartRes.Value());
        }
    }

    RefreshRegistrationStatus();
    RefreshSafeModeStatus();
}

void GeneralPage::RefreshRegistrationStatus() noexcept
{
    if (m_registrationBar == nullptr || m_registrationCard == nullptr || m_repairButton == nullptr)
    {
        return;
    }

    try
    {
        if (!m_context.interactive && !m_queryRegistration)
        {
            SetStatus(*m_registrationBar, *m_registrationCard, Severity::Info,
                      Tr("settings.general.early_load.missing"));
            return;
        }

        const auto dir = base::os::GetModuleDirectory(nullptr);
        const auto regRes = m_queryRegistration
                                ? m_queryRegistration()
                                : services::registration::QueryRegistration(
                                      dir ? services::registration::ResolveLoaderPath(dir.Value()) : std::wstring{});
        if (regRes.Failed())
        {
            SetStatus(*m_registrationBar, *m_registrationCard, Severity::Warning,
                      Tr("settings.general.early_load.query_failed"));
            m_repairButton->SetEnabled(true);
            return;
        }

        const auto& status = regRes.Value();
        const bool healthy = status.comRegistered && status.ssoRegistered && status.pathMatches;
        SetStatus(*m_registrationBar, *m_registrationCard, healthy ? Severity::Success : Severity::Warning,
                  Tr(healthy ? "settings.general.early_load.registered" : "settings.general.early_load.missing"));
        m_repairButton->SetEnabled(!healthy);
    }
    catch (...)
    {
    }
}

void GeneralPage::RefreshSafeModeStatus() noexcept
{
    if (m_safeModeBar == nullptr || m_safeModeCard == nullptr || m_exitSafeModeButton == nullptr ||
        m_context.configStore == nullptr)
    {
        return;
    }

    try
    {
        const SharedStateSnapshot snapshot = m_stateReader.ReadSnapshot(m_context.sharedStateName);
        const SafeModeStatus status = EvaluateSafeModeStatus(*m_context.configStore, snapshot);
        if (status.active)
        {
            std::wstring message = Tr("settings.general.safe_mode.active");
            message.append(L" ");
            message.append(Tr("settings.general.safe_mode.reason_prefix"));
            message.append(FormatSafeModeReason(status.reason));
            SetStatus(*m_safeModeBar, *m_safeModeCard, Severity::Warning, std::move(message));
            m_exitSafeModeButton->SetEnabled(status.reason != SafeModeReason::UnsupportedBuild);
        }
        else
        {
            SetStatus(*m_safeModeBar, *m_safeModeCard, Severity::Success, Tr("settings.general.safe_mode.inactive"));
            m_exitSafeModeButton->SetEnabled(false);
        }
    }
    catch (...)
    {
    }
}

void GeneralPage::HandleRepairRegistration() noexcept
{
    if (!m_context.interactive || m_feedbackBar == nullptr)
    {
        return;
    }

    try
    {
        const std::wstring hostExePath = ResolveSiblingPath(contracts::ids::kHostExeName);
        if (!FileExists(hostExePath))
        {
            m_feedbackBar->SetMessage(Severity::Error, Tr("settings.general.early_load.host_missing"));
            m_feedbackBar->SetVisible(true);
            return;
        }

        const HWND owner = m_context.ownerWindow ? m_context.ownerWindow() : nullptr;
        const auto res = RunElevatedHostRegister(hostExePath, owner);
        if (res.Ok() && res.Value() == 0U)
        {
            m_feedbackBar->SetMessage(Severity::Success, Tr("settings.general.early_load.repair_ok"));
            m_feedbackBar->SetVisible(true);
        }
        else
        {
            m_feedbackBar->SetMessage(Severity::Error, Tr("settings.general.early_load.repair_failed"));
            m_feedbackBar->SetVisible(true);
        }
        RefreshRegistrationStatus();
    }
    catch (...)
    {
    }
}

void GeneralPage::HandleExitSafeMode() noexcept
{
    if (m_context.configStore == nullptr || m_feedbackBar == nullptr)
    {
        return;
    }

    try
    {
        const HRESULT hr = ClearSafeModeFlags(*m_context.configStore);
        if (SUCCEEDED(hr))
        {
            m_feedbackBar->SetMessage(Severity::Info, Tr("settings.general.safe_mode.exit_done"));
            m_feedbackBar->SetVisible(true);
        }
        else
        {
            m_feedbackBar->SetMessage(Severity::Error, base::core::FormatHResult(hr));
            m_feedbackBar->SetVisible(true);
        }
        RefreshSafeModeStatus();
    }
    catch (...)
    {
    }
}

void GeneralPage::HandleRestartExplorer() noexcept
{
    if (!m_context.interactive || m_feedbackBar == nullptr)
    {
        return;
    }

    try
    {
        const HRESULT hr = RestartExplorer();
        if (SUCCEEDED(hr))
        {
            m_feedbackBar->SetMessage(Severity::Success, Tr("settings.general.safe_mode.restart_ok"));
            RefreshRegistrationStatus();
            RefreshSafeModeStatus();
        }
        else
        {
            m_feedbackBar->SetMessage(Severity::Error, Tr("settings.general.safe_mode.restart_failed"));
        }
        m_feedbackBar->SetVisible(true);
    }
    catch (...)
    {
    }
}

} // namespace gp::apps::settings
