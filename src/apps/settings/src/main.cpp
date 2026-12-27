#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/win32.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/log/log.h>
#include <gp/base/os/paths.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/settings/general.h>
#include <gp/ui/framework/app_window.h>
#include <gp/ui/framework/i18n.h>
#include <gp/ui/framework/metrics.h>
#include <gp/version.h>

#include "about/update_panel.h"
#include "app_context.h"
#include "cli.h"
#include "page_registry.h"
#include "resource.h"
#include "settings_shell.h"

#include <wil/resource.h>

#include <memory>
#include <shellapi.h>
#include <shlobj.h>

namespace
{

using gp::apps::settings::AppContext;
using gp::apps::settings::CreateDefaultPages;
using gp::apps::settings::ParseSettingsCommandLine;
using gp::apps::settings::SettingsCliOptions;
using gp::apps::settings::SettingsShell;

void InitializeSettingsLogging(const gp::base::config::ConfigStore& store) noexcept
{
    const auto localAppData = gp::base::os::GetKnownFolder(FOLDERID_LocalAppData);
    if (localAppData.Failed())
    {
        return;
    }

    gp::base::log::LogConfig config;
    config.directory = gp::base::os::JoinPath(localAppData.Value(), gp::contracts::ids::kAppDataFolder,
                                              gp::contracts::ids::kLogsFolder);
    config.fileBaseName = L"settings";
    const auto level = store.Get(gp::contracts::settings::general::kLogLevel);
    config.minLevel = static_cast<gp::base::log::LogLevel>(level);
    gp::base::log::InitializeLogging(config);
}

void ActivateExistingWindow() noexcept
{
    const HWND existing = ::FindWindowW(gp::contracts::ids::kSettingsWindowClass, nullptr);
    if (existing == nullptr)
    {
        return;
    }
    if (::IsIconic(existing) != FALSE)
    {
        (void)::ShowWindow(existing, SW_RESTORE);
    }
    else
    {
        (void)::ShowWindow(existing, SW_SHOW);
    }
    (void)::SetForegroundWindow(existing);
}

int RunSelfTest() noexcept
{
    try
    {
        gp::base::config::ConfigStore store(gp::base::config::CreateMemoryBackend());
        if (FAILED(gp::ui::framework::I18n::Global().LoadFromConfig(store)))
        {
            return 1;
        }

        AppContext context;
        context.configStore = &store;
        context.interactive = false;

        SettingsShell shell(CreateDefaultPages(context));
        if (shell.PageCount() != 4U)
        {
            return 1;
        }
        shell.RunSelfTestLayout();
        return gp::apps::settings::SelfTestUpdatePanel(context) ? 0 : 1;
    }
    catch (...)
    {
        return 1;
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand)
{
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
    GP_SCOPE_EXIT
    {
        if (argv != nullptr)
        {
            ::LocalFree(argv);
        }
    };

    const SettingsCliOptions cli = ParseSettingsCommandLine(argc, argv);
    if (cli.selfTest)
    {
        return RunSelfTest();
    }

    bool alreadyRunning = false;
    auto singletonRes = gp::base::ipc::NamedMutex::Create(gp::contracts::ids::kSettingsSingletonMutex, &alreadyRunning);
    if (singletonRes.Failed())
    {
        return 1;
    }
    if (alreadyRunning)
    {
        ActivateExistingWindow();
        return 0;
    }

    gp::base::config::ConfigStore store(
        gp::base::config::CreateRegistryBackend(HKEY_CURRENT_USER, gp::contracts::ids::kRegistryRoot));
    InitializeSettingsLogging(store);
    GP_SCOPE_EXIT
    {
        gp::base::log::ShutdownLogging();
    };

    (void)gp::ui::framework::I18n::Global().LoadFromConfig(store);

    // WM_SETICON 不接管图标所有权，图标须比窗口活得更久。
    wil::unique_hicon largeIcon;
    wil::unique_hicon smallIcon;
    gp::ui::framework::AppWindow window;
    const gp::ui::framework::Size windowSize{gp::ui::framework::metrics::kPageWidth,
                                             gp::ui::framework::metrics::kPageHeight};
    const HRESULT createHr = window.Create(gp::ui::framework::Tr("settings.app.title"), windowSize);
    if (FAILED(createHr))
    {
        GP_LOG_ERROR("settings", "failed to create settings main window: hr=0x{:08X}", static_cast<uint32_t>(createHr));
        return 1;
    }

    const auto setIcon = [&](wil::unique_hicon& icon, WPARAM type, int metric) {
        const int size = ::GetSystemMetricsForDpi(metric, ::GetDpiForWindow(window.Handle()));
        icon.reset(static_cast<HICON>(
            ::LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, size, size, LR_DEFAULTCOLOR)));
        if (icon)
        {
            ::SendMessageW(window.Handle(), WM_SETICON, type, reinterpret_cast<LPARAM>(icon.get()));
        }
    };
    setIcon(largeIcon, ICON_BIG, SM_CXICON);
    setIcon(smallIcon, ICON_SMALL, SM_CXSMICON);

    AppContext context;
    context.configStore = &store;
    context.ownerWindow = [&window]() noexcept { return window.Handle(); };
    context.interactive = true;

    try
    {
        auto shell = std::make_unique<SettingsShell>(CreateDefaultPages(context));
        if (FAILED(window.SetContent(std::move(shell))) || FAILED(window.Show(showCommand)))
        {
            return 1;
        }
    }
    catch (...)
    {
        GP_LOG_ERROR("settings", "unhandled exception while building settings pages");
        return 1;
    }

    GP_LOG_INFO("settings", "GlassPillSettings started (version={})", GP_VERSION_STRING);
    return window.RunMessageLoop().ValueOr(1);
}
