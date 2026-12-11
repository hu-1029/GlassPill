#include <gp/base/core/scope.h>
#include <gp/base/os/paths.h>

#include <algorithm>

namespace gp::base::os
{

namespace
{

constexpr bool IsSeparator(wchar_t ch) noexcept
{
    return ch == L'\\' || ch == L'/';
}

bool IsDriveRoot(std::wstring_view path) noexcept
{
    if (path.size() == 3U && path[1] == L':' && path[2] == L'\\')
    {
        return true;
    }
    if (path.size() == 7U && path.starts_with(L"\\\\?\\") && path[5] == L':' && path[6] == L'\\')
    {
        return true;
    }
    return false;
}

size_t FindFirstCreatableComponent(std::wstring_view normalized) noexcept
{
    // 扩展 UNC：\\?\UNC\server\share\...
    if (normalized.starts_with(L"\\\\?\\UNC\\"))
    {
        const size_t serverEnd = normalized.find(L'\\', 8U);
        if (serverEnd == std::wstring_view::npos)
        {
            return normalized.size();
        }
        const size_t shareEnd = normalized.find(L'\\', serverEnd + 1U);
        return (shareEnd == std::wstring_view::npos) ? normalized.size() : (shareEnd + 1U);
    }

    // 扩展驱动器路径：\\?\C:\...
    if (normalized.size() >= 7U && normalized.starts_with(L"\\\\?\\") && normalized[5] == L':' &&
        normalized[6] == L'\\')
    {
        return 7U;
    }

    // 标准 UNC：\\server\share\...
    if (normalized.starts_with(L"\\\\"))
    {
        const size_t serverEnd = normalized.find(L'\\', 2U);
        if (serverEnd == std::wstring_view::npos)
        {
            return normalized.size();
        }
        const size_t shareEnd = normalized.find(L'\\', serverEnd + 1U);
        return (shareEnd == std::wstring_view::npos) ? normalized.size() : (shareEnd + 1U);
    }

    // 标准驱动器路径：C:\...
    if (normalized.size() >= 3U && normalized[1] == L':' && normalized[2] == L'\\')
    {
        return 3U;
    }

    if (!normalized.empty() && normalized[0] == L'\\')
    {
        return 1U;
    }
    return 0U;
}

HRESULT CreateSingleDirectory(const std::wstring& dirPath) noexcept
{
    if (::CreateDirectoryW(dirPath.c_str(), nullptr) != FALSE)
    {
        return S_OK;
    }

    const DWORD err = ::GetLastError();
    if (err == ERROR_ALREADY_EXISTS)
    {
        const DWORD attrs = ::GetFileAttributesW(dirPath.c_str());
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0)
        {
            return S_OK;
        }
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }
    return (err != ERROR_SUCCESS) ? HRESULT_FROM_WIN32(err) : E_FAIL;
}

} // namespace

gp::Result<std::wstring> GetKnownFolder(REFKNOWNFOLDERID folderId) noexcept
{
    PWSTR rawPath = nullptr;
    const auto freeGuard = gp::base::core::MakeScopeExit([&]() noexcept {
        if (rawPath != nullptr)
        {
            ::CoTaskMemFree(rawPath);
        }
    });

    const HRESULT hr = ::SHGetKnownFolderPath(folderId, KF_FLAG_DEFAULT, nullptr, &rawPath);
    if (FAILED(hr))
    {
        return gp::Fail(hr);
    }
    if (rawPath == nullptr)
    {
        return gp::Fail(E_FAIL);
    }

    try
    {
        return gp::Ok(std::wstring(rawPath));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

gp::Result<std::wstring> EnsureDirectory(std::wstring_view path) noexcept
{
    if (path.empty())
    {
        return gp::Fail(E_INVALIDARG);
    }

    try
    {
        std::wstring normalized(path);
        std::replace(normalized.begin(), normalized.end(), L'/', L'\\');

        while (normalized.size() > 1U && normalized.back() == L'\\' && !IsDriveRoot(normalized))
        {
            normalized.pop_back();
        }

        if (const DWORD existingAttrs = ::GetFileAttributesW(normalized.c_str());
            existingAttrs != INVALID_FILE_ATTRIBUTES)
        {
            if ((existingAttrs & FILE_ATTRIBUTE_DIRECTORY) != 0)
            {
                return gp::Ok(std::move(normalized));
            }
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
        }

        size_t cursor = FindFirstCreatableComponent(normalized);
        while (cursor < normalized.size())
        {
            const size_t nextSep = normalized.find(L'\\', cursor);
            const size_t prefixLen = (nextSep == std::wstring::npos) ? normalized.size() : nextSep;
            if (prefixLen > cursor)
            {
                const std::wstring prefix = normalized.substr(0, prefixLen);
                const HRESULT hr = CreateSingleDirectory(prefix);
                if (FAILED(hr))
                {
                    return gp::Fail(hr);
                }
            }
            if (nextSep == std::wstring::npos)
            {
                break;
            }
            cursor = nextSep + 1U;
        }

        const DWORD finalAttrs = ::GetFileAttributesW(normalized.c_str());
        if (finalAttrs == INVALID_FILE_ATTRIBUTES || (finalAttrs & FILE_ATTRIBUTE_DIRECTORY) == 0)
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND));
        }
        return gp::Ok(std::move(normalized));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

namespace detail
{

void AppendPathSegment(std::wstring& base, std::wstring_view segment) noexcept
{
    if (segment.empty())
    {
        return;
    }

    try
    {
        if (base.empty())
        {
            base.assign(segment);
            return;
        }

        while (base.size() > 1U && IsSeparator(base.back()))
        {
            base.pop_back();
        }
        while (!segment.empty() && IsSeparator(segment.front()))
        {
            segment.remove_prefix(1U);
        }
        if (segment.empty())
        {
            return;
        }

        if (!IsSeparator(base.back()))
        {
            base.push_back(L'\\');
        }
        base.append(segment);
    }
    catch (...)
    {
        base.clear();
    }
}

} // namespace detail

} // namespace gp::base::os
