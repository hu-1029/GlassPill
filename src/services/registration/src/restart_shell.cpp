#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/paths.h>
#include <gp/base/os/process.h>
#include <gp/services/registration/lifecycle.h>

#include <wil/resource.h>
#include <wil/result.h>

#include <restartmanager.h>

namespace gp::services::registration
{
HRESULT RestartDesktopShell() noexcept
try
{
    const auto elevated = base::os::IsProcessElevated(::GetCurrentProcess());
    RETURN_HR_IF(E_ACCESSDENIED, !elevated || elevated.Value());
    const auto windows = base::os::GetKnownFolder(FOLDERID_Windows);
    RETURN_IF_FAILED(windows.Error());
    const auto explorer = base::os::JoinPath(windows.Value(), L"explorer.exe");
    const HWND shell = ::GetShellWindow();
    if (!shell)
    {
        return S_FALSE;
    }
    RM_UNIQUE_PROCESS target{};
    target.dwProcessId = base::os::GetWindowProcessId(shell);
    wil::unique_handle process(
        ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, target.dwProcessId));
    RETURN_LAST_ERROR_IF(!process);
    const auto path = base::os::GetProcessImagePath(target.dwProcessId);
    RETURN_HR_IF(E_ACCESSDENIED, !path || !base::core::EqualsIgnoreCase(path.Value(), explorer));
    FILETIME exit{}, kernel{}, user{};
    RETURN_LAST_ERROR_IF(!::GetProcessTimes(process.get(), &target.ProcessStartTime, &exit, &kernel, &user));
    DWORD session = 0;
    wchar_t key[CCH_RM_SESSION_KEY + 1]{};
    RETURN_IF_WIN32_ERROR(::RmStartSession(&session, 0, key));
    GP_SCOPE_EXIT
    {
        (void)::RmEndSession(session);
    };
    RETURN_IF_WIN32_ERROR(::RmRegisterResources(session, 0, nullptr, 1, &target, 0, nullptr));
    // 不传 RmForceShutdown，资源管理器拒绝关闭时留到下次登录。部分关闭时也要尝试恢复。
    const auto stopped = ::RmShutdown(session, 0, nullptr);
    const auto restarted = ::RmRestart(session, 0, nullptr);
    if (::WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0)
    {
        for (int i = 0; i < 50 && !::GetShellWindow(); ++i)
        {
            ::Sleep(100);
        }
        if (!::GetShellWindow())
        {
            STARTUPINFOW startup{sizeof(STARTUPINFOW)};
            wil::unique_process_information child;
            RETURN_LAST_ERROR_IF(!::CreateProcessW(explorer.c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr,
                                                   windows.Value().c_str(), &startup, &child));
        }
    }
    return HRESULT_FROM_WIN32(stopped != ERROR_SUCCESS ? stopped : restarted);
}
CATCH_RETURN()
} // namespace gp::services::registration
