#include <gp/base/core/error.h>
#include <gp/contracts/ids/ids.h>
#include <gp/services/registration/lifecycle.h>
#include <gp/version.h>

#include <wil/resource.h>
#include <wil/result.h>

#include <algorithm>
#include <filesystem>
#include <objbase.h>
#include <string>

namespace gp::services::registration
{
namespace
{
namespace fs = std::filesystem;
namespace ids = contracts::ids;

bool Missing(DWORD error) noexcept
{
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

bool Retired(std::wstring_view name) noexcept
{
    constexpr std::wstring_view prefix = L"GlassLoader.old.";
    if (!name.starts_with(prefix) || !name.ends_with(L".dll"))
    {
        return false;
    }
    name.remove_prefix(prefix.size());
    name.remove_suffix(4);
    if (name.size() == 38 && name.front() == L'{' && name.back() == L'}')
    {
        GUID id{};
        // 文件名后面还有扩展名，不能直接把子视图传给 COM。
        wchar_t token[39]{};
        name.copy(token, 38);
        return SUCCEEDED(::CLSIDFromString(token, &id));
    }
    return name.size() >= 14 && name.size() <= 20 &&
           std::ranges::all_of(name, [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; });
}

// 固定每层目录，禁止在枚举与删除之间通过替换目录跳转到其他位置。重解析点只删除链接本身。
HRESULT RemoveTree(const fs::path& path)
{
    wil::unique_hfile handle(::CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                           nullptr, OPEN_EXISTING,
                                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!handle)
    {
        const DWORD error = ::GetLastError();
        return Missing(error) ? S_OK : HRESULT_FROM_WIN32(error);
    }
    BY_HANDLE_FILE_INFORMATION info{};
    RETURN_LAST_ERROR_IF(!::GetFileInformationByHandle(handle.get(), &info));
    const bool directory = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    HRESULT result = S_OK;
    if (directory && !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
    {
        for (const auto& entry : fs::directory_iterator(path))
        {
            const auto hr = RemoveTree(entry.path());
            if (FAILED(hr))
            {
                result = hr;
            }
        }
    }
    handle.reset();
    if (!directory && (info.dwFileAttributes & FILE_ATTRIBUTE_READONLY))
    {
        // 只读 PDB 也要清理。按句柄删除当前目录项，不改动可能在外部还有硬链接的文件属性。
        wil::unique_hfile item(::CreateFileW(path.c_str(), DELETE,
                                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                             OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        FILE_DISPOSITION_INFO_EX disposition{FILE_DISPOSITION_FLAG_DELETE |
                                             FILE_DISPOSITION_FLAG_IGNORE_READONLY_ATTRIBUTE};
        if (item && ::SetFileInformationByHandle(item.get(), FileDispositionInfoEx, &disposition, sizeof(disposition)))
        {
            return S_OK;
        }
    }
    const BOOL removed = directory ? ::RemoveDirectoryW(path.c_str()) : ::DeleteFileW(path.c_str());
    if (!removed)
    {
        const DWORD error = ::GetLastError();
        if (!Missing(error))
        {
            return HRESULT_FROM_WIN32(error);
        }
    }
    return result;
}
} // namespace

bool IsLoaderFileName(std::wstring_view name) noexcept
{
    if (name == ids::kLoaderDllName)
    {
        return true;
    }
    constexpr std::wstring_view prefix = L"GlassLoader.";
    if (!name.starts_with(prefix))
    {
        return false;
    }
    name.remove_prefix(prefix.size());
    for (int i = 0; i < 4; ++i)
    {
        const auto end = name.find(L'.');
        if (!end || end > 5 || (end > 1 && name.front() == L'0'))
        {
            return false;
        }
        unsigned part = 0;
        for (const auto ch : name.substr(0, end))
        {
            if (ch < L'0' || ch > L'9')
            {
                return false;
            }
            part = part * 10 + static_cast<unsigned>(ch - L'0');
        }
        if (part > 65535)
        {
            return false;
        }
        name.remove_prefix(end + 1);
    }
    return name == L"dll";
}

std::wstring ResolveLoaderPath(std::wstring_view directory) noexcept
try
{
    if (directory.empty())
    {
        return {};
    }
    const fs::path root(directory);
    const auto versioned = root / (L"GlassLoader." GP_VERSION_WSTRING L".dll");
    const auto flags = ::GetFileAttributesW(versioned.c_str());
    if (flags == INVALID_FILE_ATTRIBUTES && Missing(::GetLastError()))
    {
        return (root / ids::kLoaderDllName).native();
    }
    return (flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ? std::wstring{} : versioned.native();
}
catch (...)
{
    return {};
}

HRESULT CleanupRetiredLoaders(std::wstring_view directory) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, directory.empty());
    const fs::path root(directory);
    const auto attributes = ::GetFileAttributesW(root.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
    {
        const DWORD error = ::GetLastError();
        return Missing(error) ? S_OK : HRESULT_FROM_WIN32(error);
    }
    RETURN_HR_IF(E_ACCESSDENIED, (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
    HRESULT result = S_OK;
    for (const auto& entry : fs::directory_iterator(root))
    {
        if (!Retired(entry.path().filename().native()))
        {
            continue;
        }
        const auto flags = ::GetFileAttributesW(entry.path().c_str());
        if (!(flags & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
            !::DeleteFileW(entry.path().c_str()))
        {
            result = S_FALSE;
        }
    }
    return result;
}
CATCH_RETURN()

HRESULT CleanupUserData(std::wstring_view localAppData, HKEY userRoot, bool purge) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, localAppData.empty() || !userRoot);
    HRESULT result = S_OK;
    if (purge)
    {
        const auto error = ::RegDeleteTreeW(userRoot, ids::kRegistryRoot);
        if (error != ERROR_SUCCESS && !Missing(error))
        {
            result = HRESULT_FROM_WIN32(error);
        }
    }
    const auto root = fs::path(localAppData) / ids::kAppDataFolder;
    wil::unique_hfile guard(::CreateFileW(root.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                          nullptr, OPEN_EXISTING,
                                          FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!guard)
    {
        const DWORD error = ::GetLastError();
        return Missing(error) ? result : HRESULT_FROM_WIN32(error);
    }
    BY_HANDLE_FILE_INFORMATION info{};
    RETURN_LAST_ERROR_IF(!::GetFileInformationByHandle(guard.get(), &info));
    RETURN_HR_IF(E_ACCESSDENIED, (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
    for (const std::wstring_view folder : {ids::kCacheFolder, ids::kSymbolsFolder, ids::kLogsFolder})
    {
        if (!purge && folder == ids::kLogsFolder)
        {
            continue;
        }
        const auto hr = RemoveTree(root / folder);
        if (FAILED(hr))
        {
            result = hr;
        }
    }
    guard.reset();
    (void)::RemoveDirectoryW(root.c_str()); // 仅移除空目录，保留未列入清理范围的文件。
    return result;
}
CATCH_RETURN()
} // namespace gp::services::registration
