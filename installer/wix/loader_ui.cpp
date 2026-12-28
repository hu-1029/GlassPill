#include <gp/base/core/scope.h>
#include <gp/base/os/paths.h>
#include <gp/contracts/ids/ids.h>

#include "installed_loader.h"

#include <atomic>
#include <iterator>
#include <msiquery.h>
#include <restartmanager.h>
#include <string_view>

namespace
{
// InstallValidate 在执行脚本之前检查文件。只有已经进入本包准备流程的维护操作才会暂存 DLL。
std::atomic_bool preparing = false;

enum class Usage
{
    Unknown,
    Free,
    Busy
};

Usage QueryUsage(PCWSTR* files, UINT count) noexcept
{
    DWORD session = 0;
    wchar_t key[CCH_RM_SESSION_KEY + 1]{};
    if (::RmStartSession(&session, 0, key) != ERROR_SUCCESS)
    {
        return Usage::Unknown;
    }
    GP_SCOPE_EXIT
    {
        (void)::RmEndSession(session);
    };
    if (::RmRegisterResources(session, count, files, 0, nullptr, 0, nullptr) != ERROR_SUCCESS)
    {
        return Usage::Unknown;
    }
    UINT needed = 0, available = 0;
    DWORD reason = 0;
    const auto result = ::RmGetList(session, &needed, &available, nullptr, &reason);
    if (result == ERROR_MORE_DATA && needed != 0)
    {
        return Usage::Busy;
    }
    return result == ERROR_SUCCESS && needed == 0 ? Usage::Free : Usage::Unknown;
}

bool OnlyLoaderInUse()
{
    namespace os = gp::base::os;
    namespace ids = gp::contracts::ids;
    const auto root = os::GetKnownFolder(FOLDERID_ProgramFilesX64);
    if (!root)
    {
        return false;
    }
    const auto host = os::JoinPath(root.Value(), L"GlassPill", ids::kHostExeName);
    const auto settings = os::JoinPath(root.Value(), L"GlassPill", ids::kSettingsExeName);
    const auto directory = os::JoinPath(root.Value(), L"GlassPill");
    const auto loader = os::JoinPath(directory, gp::installer::InstalledLoaderName(directory));
    PCWSTR apps[]{host.c_str(), settings.c_str()};
    PCWSTR dll[]{loader.c_str()};
    // 只查询，不请求关闭任何进程。任一 EXE 仍被占用或查询失败均保留系统提示。
    return QueryUsage(apps, 2) == Usage::Free && QueryUsage(dll, 1) == Usage::Busy;
}
} // namespace

extern "C" __declspec(dllexport) UINT __stdcall InitializeEmbeddedUI(MSIHANDLE, LPCWSTR, LPDWORD) noexcept
{
    preparing = false;
    return ERROR_SUCCESS; // 不改变调用者选择的原生 UI 等级。
}

extern "C" __declspec(dllexport) int __stdcall EmbeddedUIHandler(UINT message, MSIHANDLE record) noexcept
try
{
    const auto type = message & 0xff000000U;
    if (type == INSTALLMESSAGE_ACTIONSTART)
    {
        wchar_t value[128]{};
        DWORD length = static_cast<DWORD>(std::size(value));
        if (::MsiRecordGetStringW(record, 1, value, &length) == ERROR_SUCCESS)
        {
            const std::wstring_view action(value);
            if (action == L"PrepareUpgrade" || action == L"PrepareUninstall")
            {
                preparing = true;
            }
            // RemoveExistingProducts 在 InstallInitialize 后还会进入旧产品的 InstallValidate。
            // 直到外层开始暂存才结束这段保护，不能在第一次校验后恢复提示。
            else if (action == L"StageLoader" || action == L"InstallFinalize")
            {
                preparing = false;
            }
        }
    }
    else if (type == INSTALLMESSAGE_FILESINUSE && preparing && OnlyLoaderInUse())
    {
        // StageLoader 将在事务中改名。其他消息和其他占用情况交回原生 UI。
        return IDIGNORE;
    }
    return 0;
}
catch (...)
{
    return 0;
}

extern "C" __declspec(dllexport) void __stdcall ShutdownEmbeddedUI() noexcept
{
    preparing = false;
}
