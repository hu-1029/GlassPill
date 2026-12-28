#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/os/file_version.h>
#include <gp/base/os/paths.h>
#include <gp/contracts/ids/ids.h>
#include <gp/services/registration/lifecycle.h>
#include <gp/version.h>

#include "installed_loader.h"

#include <wil/resource.h>

#include <aclapi.h>
#include <iterator>
#include <msiquery.h>
#include <objbase.h>
#include <string>

namespace
{
namespace os = gp::base::os;

enum class Phase
{
    Stage,
    Restore,
    Commit
};

bool Missing(DWORD error) noexcept
{
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

// 普通宿主默认不能删除 Program Files 下的文件。只给交互用户删除已退役单个文件的权限，
// 不放开安装目录、在用文件、硬链接或重解析点。授权失败时仍保留系统启动清理。
void AllowRetiredDeletion(const std::wstring& path) noexcept
{
    wil::unique_hfile file(::CreateFileW(path.c_str(), READ_CONTROL | WRITE_DAC | FILE_READ_ATTRIBUTES,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                         FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file || !::GetFileInformationByHandle(file.get(), &info) || info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
    {
        return;
    }
    BYTE sid[SECURITY_MAX_SID_SIZE]{};
    DWORD size = sizeof(sid);
    PACL original = nullptr;
    wil::unique_hlocal_security_descriptor descriptor;
    if (!::CreateWellKnownSid(WinInteractiveSid, nullptr, sid, &size) ||
        ::GetSecurityInfo(file.get(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &original, nullptr,
                          descriptor.put()) != ERROR_SUCCESS ||
        !original)
    {
        return;
    }
    EXPLICIT_ACCESSW access{};
    access.grfAccessPermissions = DELETE;
    access.grfAccessMode = GRANT_ACCESS;
    ::BuildTrusteeWithSidW(&access.Trustee, sid);
    PACL acl = nullptr;
    if (::SetEntriesInAclW(1, &access, original, &acl) == ERROR_SUCCESS)
    {
        wil::unique_hlocal_ptr<ACL> updated(acl);
        (void)::SetSecurityInfo(file.get(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, updated.get(),
                                nullptr);
    }
}

void LogError(MSIHANDLE install, const wchar_t* message, DWORD error) noexcept
{
    PMSIHANDLE record = ::MsiCreateRecord(1);
    if (record)
    {
        ::MsiRecordSetStringW(record, 0, message);
        ::MsiRecordSetInteger(record, 1, static_cast<int>(error));
        ::MsiProcessMessage(install, INSTALLMESSAGE_INFO, record);
    }
}

void Retire(MSIHANDLE install, const std::wstring& dir, const std::wstring& backup, bool uninstall)
{
    (void)gp::services::registration::CleanupRetiredLoaders(dir);
    if (!::DeleteFileW(backup.c_str()) && !Missing(::GetLastError()))
    {
        FILETIME now{};
        ::GetSystemTimePreciseAsFileTime(&now);
        const auto ticks = (static_cast<ULONGLONG>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
        const auto retired = os::JoinPath(dir, L"GlassLoader.old." + std::to_wstring(ticks) + L".dll");
        const bool renamed = ::MoveFileW(backup.c_str(), retired.c_str()) != FALSE;
        const auto& path = renamed ? retired : backup;
        // 只登记本次退役的唯一文件名，避免下次重启误删已重装的新 DLL。
        if (!::MoveFileExW(path.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT))
        {
            LogError(install, L"GlassPill: cannot schedule retired DLL deletion, error [1]", ::GetLastError());
        }
        if (renamed)
        {
            AllowRetiredDeletion(retired);
        }
    }
    if (uninstall && !::RemoveDirectoryW(dir.c_str()) && ::GetLastError() == ERROR_DIR_NOT_EMPTY)
    {
        // Windows 仅会删除空目录，保留其他程序或用户放入的文件。
        (void)::MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
}

UINT Rotate(MSIHANDLE install, Phase phase) noexcept
try
{
    // R/U + 38 字符 GUID + 严格校验的旧加载器文件名。
    wchar_t data[96]{};
    DWORD count = static_cast<DWORD>(std::size(data));
    GUID id{};
    wchar_t token[39]{};
    if (::MsiGetPropertyW(install, L"CustomActionData", data, &count) != ERROR_SUCCESS || count <= 39 ||
        (data[0] != L'U' && data[0] != L'R') || data[1] != L'{' ||
        !gp::services::registration::IsLoaderFileName(data + 39))
    {
        return ERROR_INSTALL_FAILURE;
    }
    const std::wstring name(data + 39);
    data[39] = 0;
    if (FAILED(::CLSIDFromString(data + 1, &id)) || !::StringFromGUID2(id, token, 39))
    {
        return ERROR_INSTALL_FAILURE;
    }
    const auto root = os::GetKnownFolder(FOLDERID_ProgramFilesX64);
    if (!root)
    {
        return ERROR_INSTALL_FAILURE;
    }
    const auto dir = os::JoinPath(root.Value(), L"GlassPill");
    const auto attributes = ::GetFileAttributesW(dir.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        return Missing(::GetLastError()) ? ERROR_SUCCESS : ERROR_INSTALL_FAILURE;
    }
    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) || !(attributes & FILE_ATTRIBUTE_DIRECTORY))
    {
        return ERROR_INSTALL_FAILURE;
    }
    const auto loader = os::JoinPath(dir, name);
    const bool uninstall = data[0] == L'R';
    // 提交前的备份不能被同时登录的宿主当成可删除的旧文件。
    const auto backup = os::JoinPath(dir, std::wstring(L"GlassLoader.pending.") + token + L".dll");
    if (loader.empty() || backup.empty())
    {
        return ERROR_INSTALL_FAILURE;
    }
    if (phase == Phase::Stage)
    {
        // MSI 可能已移除旧文件，也可能因新旧组件共用 GUID 而保留。只移开确实需要更新的 DLL。
        const auto flags = ::GetFileAttributesW(loader.c_str());
        if (flags == INVALID_FILE_ATTRIBUTES)
        {
            return Missing(::GetLastError()) ? ERROR_SUCCESS : ERROR_INSTALL_FAILURE;
        }
        if (flags & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))
        {
            return ERROR_INSTALL_FAILURE;
        }
        const auto version = os::GetFileVersion(loader);
        constexpr os::FileVersion current{GP_VERSION_MAJOR, GP_VERSION_MINOR, GP_VERSION_PATCH, GP_VERSION_BUILD};
        if (!uninstall && version && version.Value() >= current)
        {
            return ERROR_SUCCESS;
        }
        if (::MoveFileW(loader.c_str(), backup.c_str()))
        {
            return ERROR_SUCCESS;
        }
        const DWORD error = ::GetLastError();
        if (uninstall &&
            (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION || error == ERROR_ACCESS_DENIED))
        {
            // 第三方句柄可能不共享删除权限。让 RemoveFiles 接管，不因暂存失败中止卸载。
            LogError(install, L"GlassPill: falling back to MSI RemoveFiles, error [1]", error);
            return ERROR_SUCCESS;
        }
        return Missing(error) ? ERROR_SUCCESS : ERROR_INSTALL_FAILURE;
    }
    if (phase == Phase::Restore)
    {
        // InstallFiles 先回滚，再恢复本次备份。绝不覆盖其他文件。
        return ::MoveFileW(backup.c_str(), loader.c_str()) || Missing(::GetLastError()) ? ERROR_SUCCESS
                                                                                        : ERROR_INSTALL_FAILURE;
    }
    Retire(install, dir, backup, uninstall);
    return ERROR_SUCCESS;
}
catch (...)
{
    return ERROR_INSTALL_FAILURE;
}
} // namespace

extern "C" __declspec(dllexport) UINT __stdcall PlanLoaderUpgrade(MSIHANDLE install) noexcept
try
{
    // 当前包仅支持固定的机器级安装目录，不能为重定向的目标移走默认目录中的 DLL。
    wchar_t target[MAX_PATH]{};
    DWORD length = MAX_PATH;
    const auto root = os::GetKnownFolder(FOLDERID_ProgramFilesX64);
    if (!root || ::MsiGetTargetPathW(install, L"INSTALLFOLDER", target, &length) != ERROR_SUCCESS ||
        !gp::base::core::EqualsIgnoreCase(target, os::JoinPath(root.Value(), L"GlassPill\\")))
    {
        return ERROR_INSTALL_FAILURE;
    }
    GUID id{};
    wchar_t token[40]{};
    INSTALLSTATE installed{}, action{};
    if (::MsiGetFeatureStateW(install, L"Main", &installed, &action) != ERROR_SUCCESS || FAILED(::CoCreateGuid(&id)) ||
        !::StringFromGUID2(id, token + 1, 39))
    {
        return ERROR_INSTALL_FAILURE;
    }
    token[0] = action == INSTALLSTATE_ABSENT ? L'R' : L'U';
    const auto data =
        std::wstring(token) + gp::installer::InstalledLoaderName(os::JoinPath(root.Value(), L"GlassPill"));
    for (const auto name : {L"StageLoader", L"RestoreLoader", L"RetireLoader"})
    {
        if (::MsiSetPropertyW(install, name, data.c_str()) != ERROR_SUCCESS)
        {
            return ERROR_INSTALL_FAILURE;
        }
    }
    return ERROR_SUCCESS;
}
catch (...)
{
    return ERROR_INSTALL_FAILURE;
}

extern "C" __declspec(dllexport) UINT __stdcall StageLoader(MSIHANDLE install) noexcept
{
    return Rotate(install, Phase::Stage);
}

extern "C" __declspec(dllexport) UINT __stdcall RestoreLoader(MSIHANDLE install) noexcept
{
    return Rotate(install, Phase::Restore);
}

extern "C" __declspec(dllexport) UINT __stdcall RetireLoader(MSIHANDLE install) noexcept
{
    return Rotate(install, Phase::Commit);
}
