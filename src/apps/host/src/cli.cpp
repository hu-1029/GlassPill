#include "cli.h"

#include <gp/base/core/strings.h>
#include <gp/contracts/ids/ids.h>

#include <string_view>

namespace gp::apps::host
{

CliOptions ParseHostCommandLine(int argc, const wchar_t* const* argv) noexcept
{
    CliOptions options;
    if (argc <= 1 || argv == nullptr)
    {
        return options;
    }

    for (int i = 1; i < argc; ++i)
    {
        if (argv[i] == nullptr)
        {
            continue;
        }

        std::wstring_view arg = gp::base::core::Trim(argv[i]);
        if (arg.size() < 2U || (arg.front() != L'/' && arg.front() != L'-'))
        {
            continue;
        }
        arg.remove_prefix(1U);

        if (gp::base::core::EqualsIgnoreCase(arg, L"register"))
        {
            options.action = HostCommandAction::Register;
        }
        else if (gp::base::core::EqualsIgnoreCase(arg, L"export-diagnostics"))
        {
            options.action = HostCommandAction::ExportDiagnostics;
        }
        else if (gp::base::core::EqualsIgnoreCase(arg, L"unregister"))
        {
            options.action = HostCommandAction::Unregister;
        }
        else if (gp::base::core::EqualsIgnoreCase(arg, L"prepare-upgrade"))
        {
            options.action = HostCommandAction::PrepareUpgrade;
        }
        else if (gp::base::core::EqualsIgnoreCase(arg, L"prepare-uninstall"))
        {
            options.action = HostCommandAction::PrepareUninstall;
        }
        else if (gp::base::core::EqualsIgnoreCase(arg, L"finish-uninstall"))
        {
            options.action = HostCommandAction::FinishUninstall;
        }
        else if (gp::base::core::EqualsIgnoreCase(arg, L"defer-cleanup"))
        {
            options.deferCleanup = true;
        }
        else if (gp::base::core::EqualsIgnoreCase(arg, L"purge-user-data"))
        {
            options.purgeUserData = true;
        }
        else if (gp::base::core::EqualsIgnoreCase(arg, L"inject"))
        {
            options.action = HostCommandAction::Inject;
        }
        else if (gp::base::core::EqualsIgnoreCase(arg, L"quit"))
        {
            options.action = HostCommandAction::Quit;
        }
        else if (gp::base::core::EqualsIgnoreCase(arg, L"safe"))
        {
            options.action = HostCommandAction::EnterSafeMode;
        }
        else if (gp::base::core::EqualsIgnoreCase(arg, L"autostart"))
        {
            options.autostart = true;
        }
        else if (gp::base::core::EqualsIgnoreCase(arg, L"postinstall"))
        {
            options.postInstall = true;
        }
        else if (gp::base::core::EqualsIgnoreCase(arg, L"postupgrade"))
        {
            options.postUpgrade = true;
        }
    }

    return options;
}

SystemCheckDecision EvaluateSystemRequirement(uint32_t osBuild, bool isAutostart) noexcept
{
    if (osBuild >= gp::contracts::ids::kMinimumBuild)
    {
        return SystemCheckDecision::Continue;
    }
    return isAutostart ? SystemCheckDecision::SilentExit : SystemCheckDecision::ShowErrorAndExit;
}

HostMessageCommand MapCliToForwardCommand(const CliOptions& options) noexcept
{
    switch (options.action)
    {
    case HostCommandAction::ExportDiagnostics:
        return HostMessageCommand::ExportDiagnostics;
    case HostCommandAction::Quit:
        return HostMessageCommand::Quit;
    case HostCommandAction::Inject:
        return HostMessageCommand::Inject;
    case HostCommandAction::EnterSafeMode:
        return HostMessageCommand::EnterSafeMode;
    case HostCommandAction::RunNormal:
        return (options.autostart || options.postInstall || options.postUpgrade) ? HostMessageCommand::None
                                                                                 : HostMessageCommand::OpenSettings;
    default:
        return HostMessageCommand::None;
    }
}

} // namespace gp::apps::host
