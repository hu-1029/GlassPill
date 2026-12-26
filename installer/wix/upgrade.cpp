#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/os/file_version.h>
#include <gp/base/os/paths.h>
#include <gp/contracts/ids/ids.h>
#include <gp/version.h>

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

UINT Rotate(MSIHANDLE install, Phase phase) noexcept
try
{
    // 提权操作只接受本事务的 GUID。固定系统目录和文件名，不使用命令行传入的安装路径。
    wchar_t data[39]{};
    DWORD count = static_cast<DWORD>(std::size(data));
    GUID id{};
    wchar_t token[39]{};
    if (::MsiGetPropertyW(install, L"CustomActionData", data, &count) != ERROR_SUCCESS || count != 38 ||
        data[0] != L'{' || FAILED(::CLSIDFromString(data, &id)) || !::StringFromGUID2(id, token, 39))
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
    const auto loader = os::JoinPath(dir, gp::contracts::ids::kLoaderDllName);
    const auto backup = os::JoinPath(dir, std::wstring(L"GlassLoader.old.") + token + L".dll");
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
        if (version && version.Value() >= current)
        {
            return ERROR_SUCCESS;
        }
        return ::MoveFileW(loader.c_str(), backup.c_str()) ? ERROR_SUCCESS : ERROR_INSTALL_FAILURE;
    }
    if (phase == Phase::Restore)
    {
        // InstallFiles 先回滚，再恢复本次备份。绝不覆盖其他文件。
        return ::MoveFileW(backup.c_str(), loader.c_str()) || Missing(::GetLastError()) ? ERROR_SUCCESS
                                                                                        : ERROR_INSTALL_FAILURE;
    }
    // 只在提交后清理。Explorer 尚持有映射时，仅安排旧副本在下次正常启动时删除。
    if (::DeleteFileW(backup.c_str()) || Missing(::GetLastError()))
    {
        return ERROR_SUCCESS;
    }
    return ::MoveFileExW(backup.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT) ? ERROR_SUCCESS : ERROR_INSTALL_FAILURE;
}
catch (...)
{
    return ERROR_INSTALL_FAILURE;
}
} // namespace

extern "C" __declspec(dllexport) UINT __stdcall PlanLoaderUpgrade(MSIHANDLE install) noexcept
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
    wchar_t token[39]{};
    if (FAILED(::CoCreateGuid(&id)) || !::StringFromGUID2(id, token, 39))
    {
        return ERROR_INSTALL_FAILURE;
    }
    for (const auto name : {L"StageLoader", L"RestoreLoader", L"RetireLoader"})
    {
        if (::MsiSetPropertyW(install, name, token) != ERROR_SUCCESS)
        {
            return ERROR_INSTALL_FAILURE;
        }
    }
    return ERROR_SUCCESS;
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
