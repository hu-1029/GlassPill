#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/base/os/os_info.h>
#include <gp/base/os/paths.h>
#include <gp/base/os/process.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/contracts/settings/general.h>
#include <gp/services/autostart/autostart.h>
#include <gp/services/displays/displays.h>
#include <gp/services/injector/injector.h>
#include <gp/services/registration/lifecycle.h>
#include <gp/services/registration/registration.h>
#include <gp/services/symbol_resolver/request_processor.h>
#include <gp/services/updater/client.h>
#include <gp/version.h>

#include "cli.h"
#include "diagnostics.h"
#include "event_loop.h"
#include "host_ipc.h"
#include "host_text.h"
#include "message_window.h"
#include "supervisor.h"
#include "tray_icon.h"

#include <wil/resource.h>

#include <shellapi.h>
#include <shlobj.h>
#include <string>
#include <string_view>
#include <utility>

namespace
{

using gp::apps::host::CliOptions;
using gp::apps::host::EvaluateSystemRequirement;
using gp::apps::host::HostCommandAction;
using gp::apps::host::HostEventLoop;
using gp::apps::host::HostMessageCommand;
using gp::apps::host::MapCliToForwardCommand;
using gp::apps::host::MessageWindow;
using gp::apps::host::MessageWindowCallbacks;
using gp::apps::host::ParseHostCommandLine;
using gp::apps::host::SendHostCommand;
using gp::apps::host::SystemCheckDecision;
using gp::apps::host::TrayIcon;
using gp::apps::host::TrayIconCallbacks;
using gp::base::i18n::GetString;

void InitializeHostLogging() noexcept
{
    const auto localAppData = gp::base::os::GetKnownFolder(FOLDERID_LocalAppData);
    if (localAppData.Failed())
    {
        return;
    }

    gp::base::log::LogConfig config;
    config.directory = gp::base::os::JoinPath(localAppData.Value(), gp::contracts::ids::kAppDataFolder,
                                              gp::contracts::ids::kLogsFolder);
    config.fileBaseName = L"host";
    gp::base::log::InitializeLogging(config);
}

void StartSymbolResolver(gp::services::symbol_resolver::RequestProcessor& processor) noexcept
{
    const auto localAppData = gp::base::os::GetKnownFolder(FOLDERID_LocalAppData);
    if (localAppData.Failed())
    {
        GP_LOG_WARN("host", "symbol resolver skipped: cannot resolve LocalAppData (0x{:08X})",
                    static_cast<DWORD>(localAppData.Error()));
        return;
    }

    const std::wstring cacheDir = gp::base::os::JoinPath(localAppData.Value(), gp::contracts::ids::kAppDataFolder,
                                                         gp::contracts::ids::kCacheFolder);

    gp::services::symbol_resolver::ProcessorPaths paths;
    paths.requestFilePath = gp::base::os::JoinPath(cacheDir, gp::contracts::ids::kSymbolRequestFile);
    paths.cacheFilePath = gp::base::os::JoinPath(cacheDir, gp::contracts::ids::kSymbolCacheFile);
    paths.localSymbolStore = gp::base::os::JoinPath(localAppData.Value(), gp::contracts::ids::kAppDataFolder,
                                                    gp::contracts::ids::kSymbolsFolder);

    gp::services::symbol_resolver::ProcessorEventNames eventNames;
    eventNames.requestEventName = gp::contracts::ids::kSymbolRequestEvent;
    eventNames.responseEventName = gp::contracts::ids::kSymbolResponseEvent;
    eventNames.requestMutexName = gp::contracts::ids::kSymbolRequestMutex;
    eventNames.cacheMutexName = gp::contracts::ids::kSymbolCacheMutex;

    // RequestProcessor::Start 会在后台线程池立即消费一次请求队列中的既有未处理请求，不阻塞宿主主线程。
    const HRESULT hr = processor.Start(std::move(paths), std::move(eventNames));
    if (FAILED(hr))
    {
        GP_LOG_WARN("host", "failed to start symbol resolver: 0x{:08X}", static_cast<DWORD>(hr));
    }
}

int RunElevatedSelf(std::wstring_view flag) noexcept
{
    const auto exePathRes = gp::base::os::GetModulePath(nullptr);
    if (exePathRes.Failed())
    {
        return 1;
    }

    const std::wstring params(flag);
    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exePathRes.Value().c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;

    if (::ShellExecuteExW(&sei) == FALSE)
    {
        return 1;
    }

    wil::unique_handle childProcess(sei.hProcess);
    if (!childProcess)
    {
        return 0;
    }

    (void)::WaitForSingleObject(childProcess.get(), INFINITE);
    DWORD exitCode = 1U;
    if (::GetExitCodeProcess(childProcess.get(), &exitCode) == FALSE)
    {
        return 1;
    }
    return static_cast<int>(exitCode);
}

HRESULT StopWindowOwner(HWND window, UINT message, WPARAM command, std::wstring_view expectedPath = {}) noexcept
{
    if (!window)
    {
        return S_FALSE;
    }
    DWORD pid = 0;
    if (!::GetWindowThreadProcessId(window, &pid))
    {
        return E_FAIL;
    }
    wil::unique_handle process(::OpenProcess(SYNCHRONIZE, FALSE, pid));
    if (!process)
    {
        return E_FAIL;
    }
    if (!expectedPath.empty())
    {
        const auto path = gp::base::os::GetProcessImagePath(pid);
        if (!path || !gp::base::core::EqualsIgnoreCase(path.Value(), expectedPath))
        {
            return E_ACCESSDENIED;
        }
    }
    if (!message || !::PostMessageW(window, message, command, 0))
    {
        return E_FAIL;
    }
    return ::WaitForSingleObject(process.get(), 5000) == WAIT_OBJECT_0 ? S_OK : HRESULT_FROM_WIN32(ERROR_TIMEOUT);
}

HRESULT StopResidentHost(std::wstring_view expectedPath = {}) noexcept
{
    return StopWindowOwner(MessageWindow::FindExisting(), MessageWindow::RegisterHostCommandMessage(),
                           static_cast<WPARAM>(HostMessageCommand::Quit), expectedPath);
}

// 由新包内嵌的宿主执行，旧版本无需认识新参数。升级只停用旧引擎，保留用户设置和登录任务。
HRESULT PrepareMaintenance(bool upgrade) noexcept
{
    namespace os = gp::base::os;
    namespace ids = gp::contracts::ids;
    const auto root = os::GetKnownFolder(FOLDERID_ProgramFilesX64);
    if (!root)
    {
        return root.Error();
    }
    const auto settings = os::JoinPath(root.Value(), L"GlassPill", ids::kSettingsExeName);
    const auto host = os::JoinPath(root.Value(), L"GlassPill", ids::kHostExeName);
    if (settings.empty() || host.empty())
    {
        return E_OUTOFMEMORY;
    }
    HRESULT hr = StopWindowOwner(::FindWindowW(ids::kSettingsWindowClass, nullptr), WM_CLOSE, 0, settings);
    if (SUCCEEDED(hr))
    {
        hr = StopResidentHost(host);
    }
    // 常驻宿主退出后才写命令，避免其最后一次发布覆盖卸载请求。用户已退出时也要通知引擎。
    return FAILED(hr) ? hr : gp::apps::host::StopAndUnloadEngine({}, {}, 5000, upgrade);
}

int HandleRegistrationCommand(bool isRegister) noexcept
{
    const auto elevatedRes = gp::base::os::IsProcessElevated(::GetCurrentProcess());
    if (elevatedRes.Failed() || !elevatedRes.Value())
    {
        return RunElevatedSelf(isRegister ? L"/register" : L"/unregister");
    }

    if (!isRegister)
    {
        const HRESULT hr = gp::services::registration::UnregisterLoader();
        // 先撤销加载点和宿主兜底，避免与常驻宿主并发写命令或在下一轮启动重新接管。
        if (FAILED(hr) || FAILED(StopResidentHost()))
        {
            return 1;
        }
        return SUCCEEDED(gp::apps::host::UnloadCurrentEngine()) ? 0 : 1;
    }

    const auto dirRes = gp::base::os::GetModuleDirectory(nullptr);
    if (dirRes.Failed())
    {
        return 1;
    }

    const auto loaderPath = gp::services::registration::ResolveLoaderPath(dirRes.Value());
    const HRESULT hr = gp::services::registration::RegisterLoader(loaderPath);
    return SUCCEEDED(hr) ? 0 : 1;
}

HRESULT ExecuteFallbackInject() noexcept
{
    const auto pidRes = gp::services::injector::FindShellExplorerPid();
    if (pidRes.Failed())
    {
        GP_LOG_WARN("host", "fallback inject skipped: shell explorer not found (0x{:08X})",
                    static_cast<DWORD>(pidRes.Error()));
        return pidRes.Error();
    }

    const auto dirRes = gp::base::os::GetModuleDirectory(nullptr);
    if (dirRes.Failed())
    {
        return dirRes.Error();
    }

    gp::services::injector::InjectOptions options;
    options.loaderPath = gp::services::registration::ResolveLoaderPath(dirRes.Value());
    return gp::services::injector::InjectLoader(pidRes.Value(), options);
}

void LaunchSettingsApp(HWND ownerHwnd) noexcept
{
    const auto dirRes = gp::base::os::GetModuleDirectory(nullptr);
    if (dirRes.Failed())
    {
        return;
    }

    const std::wstring settingsPath = gp::base::os::JoinPath(dirRes.Value(), gp::contracts::ids::kSettingsExeName);
    const DWORD attrs = ::GetFileAttributesW(settingsPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0U)
    {
        GP_LOG_INFO("host", "settings executable not found yet: '{}'", settingsPath);
        ::MessageBoxW(ownerHwnd, GetString("host.dialog.settings_not_found").c_str(),
                      GetString("host.dialog.title").c_str(), MB_OK | MB_ICONINFORMATION);
        return;
    }

    (void)::ShellExecuteW(ownerHwnd, L"open", settingsPath.c_str(), nullptr, dirRes.Value().c_str(), SW_SHOWNORMAL);
}

void ShowAboutDialog(HWND ownerHwnd) noexcept
{
    const auto text = gp::apps::host::FormatHostText("host.dialog.about_body", L"{version}", GP_VERSION_WSTRING);
    ::MessageBoxW(ownerHwnd, text.c_str(), GetString("host.dialog.about_title").c_str(), MB_OK | MB_ICONINFORMATION);
}

void ForwardCommandToExistingInstance(HostMessageCommand command) noexcept
{
    if (command == HostMessageCommand::None)
    {
        return;
    }
    const HWND existing = MessageWindow::FindExisting();
    if (existing == nullptr)
    {
        return;
    }
    const UINT msgId = MessageWindow::RegisterHostCommandMessage();
    if (msgId != 0U)
    {
        (void)::PostMessageW(existing, msgId, static_cast<WPARAM>(command), 0L);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    LARGE_INTEGER entry{};
    ::QueryPerformanceCounter(&entry);
    FILETIME entryUtc{};
    ::GetSystemTimePreciseAsFileTime(&entryUtc);
    int argc = 0;
    LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
    GP_SCOPE_EXIT
    {
        if (argv != nullptr)
        {
            ::LocalFree(argv);
        }
    };

    const CliOptions cli = ParseHostCommandLine(argc, argv);
    if (cli.action == HostCommandAction::PrepareUpgrade || cli.action == HostCommandAction::PrepareUninstall)
    {
        const HRESULT hr = PrepareMaintenance(cli.action == HostCommandAction::PrepareUpgrade);
        // MSI 把不可逆的用户清理留到提交后，避免取消或回滚误删登录任务。
        if (cli.action == HostCommandAction::PrepareUninstall && !cli.deferCleanup)
        {
            return SUCCEEDED(gp::services::autostart::DisableAutostart()) && SUCCEEDED(hr) ? 0 : 1;
        }
        return SUCCEEDED(hr) ? 0 : 1;
    }
    if (cli.action == HostCommandAction::FinishUninstall)
    {
        const auto task = gp::services::autostart::DisableAutostart();
        const auto local = gp::base::os::GetKnownFolder(FOLDERID_LocalAppData);
        const auto data =
            local ? gp::services::registration::CleanupUserData(local.Value(), HKEY_CURRENT_USER, cli.purgeUserData)
                  : local.Error();
        return SUCCEEDED(task) && SUCCEEDED(data) ? 0 : 1;
    }

    // 后台部署或从已提权的终端安装时，不为服务账户建任务，也不常驻高权限宿主。
    if (cli.postInstall || cli.postUpgrade)
    {
        DWORD session = 0;
        const auto elevated = gp::base::os::IsProcessElevated(::GetCurrentProcess());
        if (elevated.Failed() || elevated.Value() || !::ProcessIdToSessionId(::GetCurrentProcessId(), &session) ||
            session == 0)
        {
            return 0;
        }
    }

    // /quit 优先处理：无需系统版本检查或弹窗，若无已运行实例则立即以退出码 0 正常退出。
    if (cli.action == HostCommandAction::Quit)
    {
        ForwardCommandToExistingInstance(HostMessageCommand::Quit);
        return 0;
    }

    if (cli.action == HostCommandAction::Register || cli.action == HostCommandAction::Unregister)
    {
        return HandleRegistrationCommand(cli.action == HostCommandAction::Register);
    }

    gp::base::config::ConfigStore store(
        gp::base::config::CreateRegistryBackend(HKEY_CURRENT_USER, gp::contracts::ids::kRegistryRoot));
    const auto readLanguage = [&store] {
        const auto language = store.Get(gp::contracts::settings::general::kLanguage);
        return gp::base::i18n::LanguagePreferenceFromCode(static_cast<uint32_t>(language));
    };
    (void)gp::base::i18n::InitializeDefaultTable(instance, readLanguage());

    const auto osInfoRes = gp::base::os::QueryOsInfo();
    const uint32_t osBuild = osInfoRes.Ok() ? osInfoRes.Value().build : 0U;
    const SystemCheckDecision decision = EvaluateSystemRequirement(osBuild, cli.autostart);
    if (decision == SystemCheckDecision::ShowErrorAndExit)
    {
        ::MessageBoxW(nullptr, GetString("host.dialog.win11_required").c_str(), GetString("host.dialog.title").c_str(),
                      MB_OK | MB_ICONERROR);
        return 1;
    }
    if (decision == SystemCheckDecision::SilentExit)
    {
        return 0;
    }

    gp::apps::host::DiagnosticsExport diagnostics;
    if (cli.action != HostCommandAction::ExportDiagnostics)
        InitializeHostLogging();
    GP_SCOPE_EXIT
    {
        gp::base::log::ShutdownLogging();
    };

    // 在单实例检查前完成设置，即便用户已经手动启动了宿主。
    if (cli.postInstall && cli.action == HostCommandAction::RunNormal)
    {
        const auto path = gp::base::os::GetModulePath(nullptr);
        const HRESULT hr = path.Failed() ? path.Error() : gp::services::autostart::EnableAutostart({path.Value()});
        if (FAILED(hr))
        {
            GP_LOG_WARN("host", "failed to enable autostart after install: 0x{:08X}", static_cast<DWORD>(hr));
        }
    }

    bool alreadyRunning = false;
    auto singletonRes = gp::base::ipc::NamedMutex::Create(gp::contracts::ids::kHostSingletonMutex, &alreadyRunning);
    if (singletonRes.Failed())
    {
        GP_LOG_ERROR("host", "failed to create host singleton mutex: 0x{:08X}",
                     static_cast<DWORD>(singletonRes.Error()));
        return 1;
    }

    if (alreadyRunning)
    {
        ForwardCommandToExistingInstance(MapCliToForwardCommand(cli));
        return 0;
    }

    // 尚无宿主常驻实例时，一次性命令行动作执行完毕即退出。
    if (cli.action == HostCommandAction::ExportDiagnostics)
        return diagnostics.RunOnce();
    if (cli.action == HostCommandAction::Inject)
    {
        return SUCCEEDED(ExecuteFallbackInject()) ? 0 : 1;
    }
    if (cli.action == HostCommandAction::EnterSafeMode)
    {
        return SUCCEEDED(SendHostCommand(gp::contracts::ipc::HostCommand::EnterSafeMode, {}, {}, false)) ? 0 : 1;
    }

    LARGE_INTEGER frequency{};
    ::QueryPerformanceFrequency(&frequency);
    FILETIME created{}, exited{}, kernel{}, user{};
    const auto ticks = [](FILETIME t) { return (static_cast<ULONGLONG>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    const auto createdUtc =
        ::GetProcessTimes(::GetCurrentProcess(), &created, &exited, &kernel, &user) ? ticks(created) : 0;
    GP_LOG_INFO("boot", "host={} event=HostEntry qpc={} hz={} autostart={} createdUtc100ns={} entryUtc100ns={}",
                ::GetCurrentProcessId(), entry.QuadPart, frequency.QuadPart, cli.autostart, createdUtc,
                ticks(entryUtc));

    if (const auto dir = gp::base::os::GetModuleDirectory(nullptr); dir)
    {
        (void)gp::services::registration::CleanupRetiredLoaders(dir.Value());
    }

    HostEventLoop eventLoop;
    gp::services::displays::Publisher displays;
    MessageWindow messageWindow;
    TrayIcon trayIcon;
    gp::services::symbol_resolver::RequestProcessor symbolResolver;
    gp::apps::host::Supervisor supervisor(eventLoop, trayIcon);

    // 只在用户打开菜单或请求重载时读取偏好，复用启动时加载的双语资源。
    const auto refreshLanguage = [&] {
        const auto locale = gp::base::i18n::ResolveLocale(readLanguage());
        if (locale != gp::base::i18n::DefaultLocale())
        {
            gp::base::i18n::SetDefaultLocale(locale);
            trayIcon.RefreshTooltip();
        }
    };
    const auto reloadSettings = [&] {
        refreshLanguage();
        (void)SendHostCommand(gp::contracts::ipc::HostCommand::ReloadSettings);
    };

    const auto exportReport = [&] {
        refreshLanguage();
        diagnostics.Start(messageWindow.BroadcastHwnd());
    };
    MessageWindowCallbacks windowCallbacks;
    windowCallbacks.onDisplaysChanged = [&] { displays.Refresh(); };
    windowCallbacks.onDiagnosticsReady = [&] { diagnostics.Complete(messageWindow.BroadcastHwnd()); };
    windowCallbacks.onTaskbarCreated = [&] {
        trayIcon.OnTaskbarCreated();
        supervisor.OnTaskbarCreated(true);
    };
    windowCallbacks.onThemeChanged = [&trayIcon] { trayIcon.RefreshThemeIcon(); };
    windowCallbacks.onTrayCallback = [&trayIcon](WPARAM wParam, LPARAM lParam) {
        trayIcon.HandleCallback(wParam, lParam);
    };
    windowCallbacks.onSessionEnd = [&eventLoop] { eventLoop.RequestQuit(0); };
    windowCallbacks.onHostCommand = [&](HostMessageCommand command) {
        switch (command)
        {
        case HostMessageCommand::Quit:
            eventLoop.RequestQuit(0);
            break;
        case HostMessageCommand::Inject:
            (void)ExecuteFallbackInject();
            break;
        case HostMessageCommand::EnterSafeMode:
            (void)SendHostCommand(gp::contracts::ipc::HostCommand::EnterSafeMode);
            break;
        case HostMessageCommand::ExportDiagnostics:
            exportReport();
            break;
        case HostMessageCommand::OpenSettings:
            LaunchSettingsApp(messageWindow.BroadcastHwnd());
            break;
        case HostMessageCommand::ReloadSettings:
            reloadSettings();
            break;
        default:
            break;
        }
    };

    LARGE_INTEGER windowsReady{}, iconReady{}, symbolsReady{}, monitorReady{};
    const HRESULT windowHr = messageWindow.Create(instance, std::move(windowCallbacks));
    ::QueryPerformanceCounter(&windowsReady);
    if (FAILED(windowHr))
    {
        GP_LOG_ERROR("host", "failed to create host message windows: 0x{:08X}", static_cast<DWORD>(windowHr));
        return 1;
    }

    TrayIconCallbacks trayCallbacks;
    trayCallbacks.onBeforeMenu = refreshLanguage;
    trayCallbacks.hasUpdate = [&store] { return gp::services::updater::HasUpdateHint(store); };
    trayCallbacks.onOpenSettings = [&messageWindow] { LaunchSettingsApp(messageWindow.BroadcastHwnd()); };
    trayCallbacks.onTogglePause = [](bool paused) {
        const auto cmd = paused ? gp::contracts::ipc::HostCommand::StopAllFeatures
                                : gp::contracts::ipc::HostCommand::StartAllFeatures;
        (void)SendHostCommand(cmd);
    };
    trayCallbacks.onReload = reloadSettings;
    trayCallbacks.onExportDiagnostics = exportReport;
    trayCallbacks.onAbout = [&messageWindow] { ShowAboutDialog(messageWindow.BroadcastHwnd()); };
    trayCallbacks.onQuit = [&eventLoop] { eventLoop.RequestQuit(0); };

    const HRESULT trayHr = trayIcon.Create(instance, messageWindow.BroadcastHwnd(), MessageWindow::kTrayCallbackMessage,
                                           std::move(trayCallbacks));
    ::QueryPerformanceCounter(&iconReady);
    if (FAILED(trayHr))
    {
        GP_LOG_ERROR("host", "failed to initialize tray icon: 0x{:08X}", static_cast<DWORD>(trayHr));
        return 1;
    }

    const auto displayHr = displays.Start(createdUtc);
    if (FAILED(displayHr))
        GP_LOG_WARN("host", "display publication unavailable: 0x{:08X}", static_cast<DWORD>(displayHr));
    StartSymbolResolver(symbolResolver);
    ::QueryPerformanceCounter(&symbolsReady);

    const HRESULT supervisorHr = supervisor.Start();
    ::QueryPerformanceCounter(&monitorReady);
    GP_LOG_INFO(
        "boot", "host={} event=HostReady qpc={} windows={} icon={} symbols={} priorityClass={} threadPriority={}",
        ::GetCurrentProcessId(), monitorReady.QuadPart, windowsReady.QuadPart, iconReady.QuadPart,
        symbolsReady.QuadPart, ::GetPriorityClass(::GetCurrentProcess()), ::GetThreadPriority(::GetCurrentThread()));
    if (FAILED(supervisorHr))
    {
        GP_LOG_WARN("host", "engine supervision unavailable: 0x{:08X}", static_cast<DWORD>(supervisorHr));
        trayIcon.SetTooltipKey("host.tooltip.disconnected");
        trayIcon.FlushPendingIcon();
    }

    // 启动初始化完成后执行一次工作集修剪，回收一次性初始化页（无定时轮询）。
    (void)::SetProcessWorkingSetSize(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));

    GP_LOG_INFO("host", "GlassPill host started (version={}, autostart={})", GP_VERSION_STRING, cli.autostart);
    gp::services::updater::BackgroundChecks updates;
    const HRESULT updateHr = updates.Start(store);
    if (FAILED(updateHr))
        GP_LOG_WARN("host", "failed to schedule update check: 0x{:08X}", static_cast<DWORD>(updateHr));
    const int exitCode = eventLoop.Run();
    displays.Stop();
    symbolResolver.Stop();
    trayIcon.Destroy();
    messageWindow.Destroy();
    return exitCode;
}
