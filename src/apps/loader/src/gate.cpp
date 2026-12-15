#include "gate.h"

#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/os_info.h>
#include <gp/base/os/process.h>
#include <gp/contracts/ids/ids.h>

#include <shellapi.h>

namespace gp::apps::loader
{
namespace
{
std::optional<DWORD> Owner(HWND window) noexcept
{
    if (!window)
    {
        return std::nullopt;
    }
    return base::os::GetWindowProcessId(window);
}

bool HasNoArguments(PCWSTR commandLine) noexcept
{
    // 空串会让 CommandLineToArgvW 自动补上当前进程路径，不能视为有效证据。
    if (!commandLine || !*commandLine)
    {
        return false;
    }
    int count = 0;
    auto args = ::CommandLineToArgvW(commandLine, &count);
    if (!args)
    {
        return false;
    }
    GP_SCOPE_EXIT
    {
        ::LocalFree(args);
    };
    return count == 1 && *args[0] != L'\0';
}

Reason CheckProcess(LoadPath path) noexcept
{
    const auto name = base::os::GetCurrentProcessName();
    if (!name || !base::core::EqualsIgnoreCase(name.Value(), L"explorer.exe"))
    {
        return Reason::NotExplorer;
    }
    GateInputs inputs{::GetCurrentProcessId(), Owner(::GetShellWindow()),
                      Owner(::FindWindowW(L"Shell_TrayWnd", nullptr)), ::GetCommandLineW(), std::nullopt};
    const auto os = base::os::QueryOsInfo();
    if (os)
    {
        inputs.build = os.Value().build;
    }
    return EvaluateGate(path, inputs);
}

PCSTR RejectionMessage(Reason reason) noexcept
{
    switch (reason)
    {
    case Reason::NotExplorer:
        return "[loader] activation skipped: not explorer.exe\n";
    case Reason::NotShell:
        return "[loader] activation skipped: shell ownership not established\n";
    case Reason::HasArguments:
        return "[loader] activation skipped: expected a bare shell command line\n";
    case Reason::UnknownBuild:
        return "[loader] activation skipped: build unavailable\n";
    case Reason::UnsupportedBuild:
        return "[loader] activation skipped: build below minimum\n";
    default:
        return "[loader] activation skipped: unknown reason\n";
    }
}
} // namespace

Reason EvaluateGate(LoadPath path, const GateInputs& inputs) noexcept
{
    if (!inputs.pid)
    {
        return Reason::NotShell;
    }
    if (inputs.shellPid != inputs.pid && inputs.trayPid != inputs.pid)
    {
        if (inputs.shellPid || inputs.trayPid || path != LoadPath::ShellServiceObject)
        {
            return Reason::NotShell;
        }
        if (!HasNoArguments(inputs.commandLine))
        {
            return Reason::HasArguments;
        }
    }
    if (!inputs.build)
    {
        return Reason::UnknownBuild;
    }
    return *inputs.build >= contracts::ids::kMinimumBuild ? Reason::Allowed : Reason::UnsupportedBuild;
}

bool ShouldActivate(LoadPath path, Reason* out) noexcept
{
    const Reason reason = CheckProcess(path);
    if (out)
    {
        *out = reason;
    }
    if (reason != Reason::Allowed)
    {
        // 此时异步日志尚未启动，拒绝路径不创建日志线程或文件。
        ::OutputDebugStringA(RejectionMessage(reason));
        return false;
    }
    return true;
}
} // namespace gp::apps::loader
