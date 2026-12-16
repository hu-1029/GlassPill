#include <gp/base/core/scope.h>
#include <gp/base/core/win32.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/base/os/os_info.h>
#include <gp/base/os/paths.h>
#include <gp/base/os/process.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/services/injector/injector.h>
#include <gp/services/registration/registration.h>
#include <gp/services/symbol_resolver/request_processor.h>
#include <gp/version.h>

#include "cli.h"
#include "event_loop.h"
#include "host_ipc.h"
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
        return SUCCEEDED(hr) ? 0 : 1;
    }

    const auto dirRes = gp::base::os::GetModuleDirectory(nullptr);
    if (dirRes.Failed())
    {
        return 1;
    }

    const std::wstring loaderPath = gp::base::os::JoinPath(dirRes.Value(), gp::contracts::ids::kLoaderDllName);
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
    options.loaderPath = gp::base::os::JoinPath(dirRes.Value(), gp::contracts::ids::kLoaderDllName);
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
        ::MessageBoxW(ownerHwnd, L"设置中心（GlassPillSettings.exe）尚未安装。", L"GlassPill",
                      MB_OK | MB_ICONINFORMATION);
        return;
    }

    (void)::ShellExecuteW(ownerHwnd, L"open", settingsPath.c_str(), nullptr, dirRes.Value().c_str(), SW_SHOWNORMAL);
}

void ShowAboutDialog(HWND ownerHwnd) noexcept
{
    std::wstring text = L"GlassPill 宿主程序\n版本：";
    text.append(GP_VERSION_WSTRING);
    text.append(L"\n\n说明：「退出」默认仅退出托盘宿主程序（GlassPill.exe），\n");
    text.append(L"已加载的任务栏与桌面外观效果不依赖宿主常驻，将继续保持运行。");
    ::MessageBoxW(ownerHwnd, text.c_str(), L"关于 GlassPill", MB_OK | MB_ICONINFORMATION);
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

    const auto osInfoRes = gp::base::os::QueryOsInfo();
    const uint32_t osBuild = osInfoRes.Ok() ? osInfoRes.Value().build : 0U;
    const SystemCheckDecision decision = EvaluateSystemRequirement(osBuild, cli.autostart);
    if (decision == SystemCheckDecision::ShowErrorAndExit)
    {
        ::MessageBoxW(nullptr, L"本软件需要 Windows 11 22H2 或更高版本", L"GlassPill", MB_OK | MB_ICONERROR);
        return 1;
    }
    if (decision == SystemCheckDecision::SilentExit)
    {
        return 0;
    }

    InitializeHostLogging();
    GP_SCOPE_EXIT
    {
        gp::base::log::ShutdownLogging();
    };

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
    if (cli.action == HostCommandAction::Inject)
    {
        return SUCCEEDED(ExecuteFallbackInject()) ? 0 : 1;
    }
    if (cli.action == HostCommandAction::EnterSafeMode)
    {
        return SUCCEEDED(SendHostCommand(gp::contracts::ipc::HostCommand::EnterSafeMode, {}, {}, false)) ? 0 : 1;
    }

    HostEventLoop eventLoop;
    MessageWindow messageWindow;
    TrayIcon trayIcon;
    gp::services::symbol_resolver::RequestProcessor symbolResolver;
    gp::apps::host::Supervisor supervisor(eventLoop, trayIcon);

    MessageWindowCallbacks windowCallbacks;
    windowCallbacks.onTaskbarCreated = [&] {
        trayIcon.OnTaskbarCreated();
        supervisor.OnTaskbarCreated();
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
        case HostMessageCommand::OpenSettings:
            LaunchSettingsApp(messageWindow.BroadcastHwnd());
            break;
        case HostMessageCommand::ReloadSettings:
            (void)SendHostCommand(gp::contracts::ipc::HostCommand::ReloadSettings);
            break;
        default:
            break;
        }
    };

    const HRESULT windowHr = messageWindow.Create(instance, std::move(windowCallbacks));
    if (FAILED(windowHr))
    {
        GP_LOG_ERROR("host", "failed to create host message windows: 0x{:08X}", static_cast<DWORD>(windowHr));
        return 1;
    }

    TrayIconCallbacks trayCallbacks;
    trayCallbacks.onOpenSettings = [&messageWindow] { LaunchSettingsApp(messageWindow.BroadcastHwnd()); };
    trayCallbacks.onTogglePause = [](bool paused) {
        const auto cmd = paused ? gp::contracts::ipc::HostCommand::StopAllFeatures
                                : gp::contracts::ipc::HostCommand::StartAllFeatures;
        (void)SendHostCommand(cmd);
    };
    trayCallbacks.onReload = [] { (void)SendHostCommand(gp::contracts::ipc::HostCommand::ReloadSettings); };
    trayCallbacks.onExportDiagnostics = [&messageWindow] {
        ::MessageBoxW(messageWindow.BroadcastHwnd(), L"导出诊断信息功能将在后续版本中提供。", L"GlassPill",
                      MB_OK | MB_ICONINFORMATION);
    };
    trayCallbacks.onAbout = [&messageWindow] { ShowAboutDialog(messageWindow.BroadcastHwnd()); };
    trayCallbacks.onQuit = [&eventLoop] { eventLoop.RequestQuit(0); };

    const HRESULT trayHr = trayIcon.Create(instance, messageWindow.BroadcastHwnd(), MessageWindow::kTrayCallbackMessage,
                                           std::move(trayCallbacks));
    if (FAILED(trayHr))
    {
        GP_LOG_ERROR("host", "failed to initialize tray icon: 0x{:08X}", static_cast<DWORD>(trayHr));
        return 1;
    }

    StartSymbolResolver(symbolResolver);

    const HRESULT supervisorHr = supervisor.Start();
    if (FAILED(supervisorHr))
    {
        GP_LOG_WARN("host", "engine supervision unavailable: 0x{:08X}", static_cast<DWORD>(supervisorHr));
        trayIcon.SetTooltip(L"GlassPill · 无法连接引擎");
    }

    // 启动初始化完成后执行一次工作集修剪，回收一次性初始化页（无定时轮询）。
    (void)::SetProcessWorkingSetSize(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));

    GP_LOG_INFO("host", "GlassPill host started (version={}, autostart={})", GP_VERSION_STRING, cli.autostart);
    const int exitCode = eventLoop.Run();
    symbolResolver.Stop();
    trayIcon.Destroy();
    messageWindow.Destroy();
    return exitCode;
}
