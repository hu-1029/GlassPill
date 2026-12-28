#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>
#include <gp/base/os/process.h>
#include <gp/base/os/registry.h>
#include <gp/contracts/ids/ids.h>
#include <gp/services/registration/lifecycle.h>
#include <gp/services/registration/registration.h>

#include <string>
#include <string_view>

namespace gp::services::registration
{

namespace
{

using gp::base::core::EqualsIgnoreCase;
using gp::base::core::FormatGuid;
using gp::base::core::Trim;
using gp::base::os::IsProcessElevated;
using gp::base::os::RegKey;
using gp::base::os::RegView;

constexpr bool IsNotFoundError(HRESULT hr) noexcept
{
    return hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
}

constexpr bool IsMissingOrWrongType(HRESULT hr) noexcept
{
    return IsNotFoundError(hr) || hr == HRESULT_FROM_WIN32(ERROR_UNSUPPORTED_TYPE);
}

bool RequiresElevation(const RegistryRoot& root) noexcept
{
    return root.rootKey == HKEY_LOCAL_MACHINE || root.rootKey == HKEY_CLASSES_ROOT || root.rootKey == HKEY_USERS;
}

std::wstring_view TrimBackslashes(std::wstring_view path) noexcept
{
    while (!path.empty() && path.front() == L'\\')
    {
        path.remove_prefix(1U);
    }
    while (!path.empty() && path.back() == L'\\')
    {
        path.remove_suffix(1U);
    }
    return path;
}

std::wstring JoinRegistrySubPath(std::wstring_view prefix, std::wstring_view relative)
{
    const std::wstring_view cleanPrefix = TrimBackslashes(prefix);
    const std::wstring_view cleanRelative = TrimBackslashes(relative);
    if (cleanPrefix.empty())
    {
        return std::wstring(cleanRelative);
    }
    if (cleanRelative.empty())
    {
        return std::wstring(cleanPrefix);
    }

    std::wstring result;
    result.reserve(cleanPrefix.size() + 1U + cleanRelative.size());
    result.append(cleanPrefix);
    result.push_back(L'\\');
    result.append(cleanRelative);
    return result;
}

std::wstring FormatLoaderClsid()
{
    return FormatGuid(gp::contracts::ids::CLSID_GlassLoaderShellService);
}

std::wstring NormalizePathForCompare(std::wstring_view path)
{
    path = Trim(path);
    if (path.size() >= 2U && path.front() == L'"' && path.back() == L'"')
    {
        path.remove_prefix(1U);
        path.remove_suffix(1U);
        path = Trim(path);
    }
    if (path.empty())
    {
        return {};
    }

    std::wstring cleaned(path);
    for (wchar_t& ch : cleaned)
    {
        if (ch == L'/')
        {
            ch = L'\\';
        }
    }

    // GetFullPathNameW 仅做词法规范化，不要求目标文件已存在于磁盘。
    const DWORD required = ::GetFullPathNameW(cleaned.c_str(), 0, nullptr, nullptr);
    if (required > 0)
    {
        std::wstring full(static_cast<size_t>(required), L'\0');
        const DWORD written = ::GetFullPathNameW(cleaned.c_str(), required, full.data(), nullptr);
        if (written > 0 && written < required)
        {
            full.resize(static_cast<size_t>(written));
            cleaned = std::move(full);
        }
    }

    // 去除常规盘符路径的扩展长度前缀 \\?\，避免与普通路径比较失配。
    if (cleaned.size() >= 7U && cleaned.starts_with(L"\\\\?\\") && cleaned[5] == L':')
    {
        cleaned.erase(0U, 4U);
    }

    while (cleaned.size() > 3U && cleaned.back() == L'\\')
    {
        cleaned.pop_back();
    }
    return cleaned;
}

bool PathsEqual(std::wstring_view lhs, std::wstring_view rhs)
{
    const std::wstring normLhs = NormalizePathForCompare(lhs);
    const std::wstring normRhs = NormalizePathForCompare(rhs);
    if (normLhs.empty() || normRhs.empty())
    {
        return false;
    }
    return EqualsIgnoreCase(normLhs, normRhs);
}

HRESULT CheckElevationIfRequired(const RegistryRoot& root) noexcept
{
    if (!RequiresElevation(root))
    {
        return S_OK;
    }

    const auto elevatedRes = IsProcessElevated(::GetCurrentProcess());
    if (elevatedRes.Failed() || !elevatedRes.Value())
    {
        GP_LOG_WARN("registration", "operation denied: administrator privileges required");
        return E_ACCESSDENIED;
    }
    return S_OK;
}

HRESULT DeleteKeyTreeIfExists(const RegistryRoot& root, std::wstring_view parentRelativePath,
                              const std::wstring& keyName) noexcept
{
    try
    {
        const std::wstring parentPath = JoinRegistrySubPath(root.subKeyPrefix, parentRelativePath);
        auto parentRes = RegKey::Open(root.rootKey, parentPath, KEY_READ, RegView::Force64);
        if (parentRes.Failed())
        {
            return IsNotFoundError(parentRes.Error()) ? S_OK : parentRes.Error();
        }

        // 仅对目标 {CLSID} 子键本身申请删除、写入值与枚举权限（RegDeleteTreeW 清理值需 KEY_SET_VALUE），
        // 不对系统父键申请 DELETE。
        constexpr REGSAM kDeleteTreeAccess = DELETE | KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | KEY_SET_VALUE;
        auto targetRes = RegKey::Open(parentRes.Value().Get(), keyName, kDeleteTreeAccess, RegView::Force64);
        if (targetRes.Failed())
        {
            return IsNotFoundError(targetRes.Error()) ? S_OK : targetRes.Error();
        }

        const HRESULT clearHr = targetRes.Value().DeleteSubTree(L"");
        if (FAILED(clearHr) && !IsNotFoundError(clearHr))
        {
            return clearHr;
        }
        targetRes.Value().Close();

        const LSTATUS delStatus = ::RegDeleteKeyExW(parentRes.Value().Get(), keyName.c_str(), KEY_WOW64_64KEY, 0);
        if (delStatus == ERROR_SUCCESS || delStatus == ERROR_FILE_NOT_FOUND || delStatus == ERROR_PATH_NOT_FOUND)
        {
            return S_OK;
        }
        return HRESULT_FROM_WIN32(delStatus);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

} // namespace

gp::Result<RegistrationStatus> QueryRegistration(std::wstring_view expectedDllPath, const RegistryRoot& root) noexcept
{
    if (root.rootKey == nullptr)
    {
        return gp::Fail(E_INVALIDARG);
    }

    try
    {
        const std::wstring clsidStr = FormatLoaderClsid();
        if (clsidStr.empty())
        {
            return gp::Fail(E_OUTOFMEMORY);
        }

        RegistrationStatus status{};
        if (RequiresElevation(root))
        {
            const auto elevatedRes = IsProcessElevated(::GetCurrentProcess());
            status.elevatedRequired = !(elevatedRes.Ok() && elevatedRes.Value());
        }

        // 1. 查询 COM CLSID\InprocServer32（64 位原生视图，ARM64 亦使用原生视图）
        const std::wstring inprocRel =
            JoinRegistrySubPath(JoinRegistrySubPath(kClsidRootRelativePath, clsidStr), kInprocServer32SubKey);
        const std::wstring inprocPath = JoinRegistrySubPath(root.subKeyPrefix, inprocRel);
        auto inprocKeyRes = RegKey::Open(root.rootKey, inprocPath, KEY_READ, RegView::Force64);
        if (inprocKeyRes.Ok())
        {
            const RegKey& inprocKey = inprocKeyRes.Value();
            const auto dllRes = inprocKey.ReadString(L"");
            if (dllRes.Ok())
            {
                status.registeredDllPath = dllRes.Value();
            }
            else if (!IsMissingOrWrongType(dllRes.Error()))
            {
                return gp::Fail(dllRes.Error());
            }

            const auto threadModelRes = inprocKey.ReadString(kThreadingModelValueName);
            if (threadModelRes.Ok())
            {
                const bool isApartment = EqualsIgnoreCase(threadModelRes.Value(), kThreadingModelValue);
                status.comRegistered = !status.registeredDllPath.empty() && isApartment;
            }
            else if (!IsMissingOrWrongType(threadModelRes.Error()))
            {
                return gp::Fail(threadModelRes.Error());
            }
        }
        else if (!IsNotFoundError(inprocKeyRes.Error()))
        {
            return gp::Fail(inprocKeyRes.Error());
        }

        // 2. 查询 ShellServiceObjects\{CLSID} 与 AutoStart 值
        const std::wstring ssoRel = JoinRegistrySubPath(kSsoRootRelativePath, clsidStr);
        const std::wstring ssoPath = JoinRegistrySubPath(root.subKeyPrefix, ssoRel);
        auto ssoKeyRes = RegKey::Open(root.rootKey, ssoPath, KEY_READ, RegView::Force64);
        if (ssoKeyRes.Ok())
        {
            const auto autoStartRes = ssoKeyRes.Value().ReadString(kAutoStartValueName);
            if (autoStartRes.Ok())
            {
                status.ssoRegistered = true;
            }
            else if (!IsMissingOrWrongType(autoStartRes.Error()))
            {
                return gp::Fail(autoStartRes.Error());
            }
        }
        else if (!IsNotFoundError(ssoKeyRes.Error()))
        {
            return gp::Fail(ssoKeyRes.Error());
        }

        status.pathMatches = !status.registeredDllPath.empty() && !expectedDllPath.empty() &&
                             PathsEqual(status.registeredDllPath, expectedDllPath);
        return gp::Ok(std::move(status));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

gp::Result<RegistrationStatus> QueryLoaderRegistration(std::wstring_view directory, const RegistryRoot& root) noexcept
{
    return QueryRegistration(ResolveLoaderPath(directory), root);
}

HRESULT RegisterLoader(std::wstring_view dllPath, const RegistryRoot& root) noexcept
{
    if (root.rootKey == nullptr)
    {
        return E_INVALIDARG;
    }

    const std::wstring_view trimmedPath = Trim(dllPath);
    if (trimmedPath.empty() || trimmedPath.find(L'\0') != std::wstring_view::npos)
    {
        return E_INVALIDARG;
    }

    const HRESULT elevHr = CheckElevationIfRequired(root);
    if (FAILED(elevHr))
    {
        return elevHr;
    }

    try
    {
        const std::wstring clsidStr = FormatLoaderClsid();
        if (clsidStr.empty())
        {
            return E_OUTOFMEMORY;
        }

        // 1. 写入 CLSID\{CLSID_GlassLoaderShellService} 及 InprocServer32（64 位原生视图）
        const std::wstring clsidRel = JoinRegistrySubPath(kClsidRootRelativePath, clsidStr);
        const std::wstring clsidPath = JoinRegistrySubPath(root.subKeyPrefix, clsidRel);
        auto clsidKeyRes = RegKey::Create(root.rootKey, clsidPath, KEY_WRITE, RegView::Force64);
        if (clsidKeyRes.Failed())
        {
            GP_LOG_ERROR("registration", "create CLSID key failed: hr=0x{:08X}",
                         static_cast<uint32_t>(clsidKeyRes.Error()));
            return clsidKeyRes.Error();
        }

        HRESULT hr = clsidKeyRes.Value().WriteString(L"", kLoaderDescription);
        if (FAILED(hr))
        {
            GP_LOG_ERROR("registration", "write CLSID description failed: hr=0x{:08X}", static_cast<uint32_t>(hr));
            return hr;
        }

        auto inprocKeyRes =
            RegKey::Create(clsidKeyRes.Value().Get(), kInprocServer32SubKey, KEY_WRITE, RegView::Force64);
        if (inprocKeyRes.Failed())
        {
            GP_LOG_ERROR("registration", "create InprocServer32 key failed: hr=0x{:08X}",
                         static_cast<uint32_t>(inprocKeyRes.Error()));
            return inprocKeyRes.Error();
        }

        hr = inprocKeyRes.Value().WriteString(L"", trimmedPath);
        if (FAILED(hr))
        {
            GP_LOG_ERROR("registration", "write InprocServer32 path failed: hr=0x{:08X}", static_cast<uint32_t>(hr));
            return hr;
        }

        hr = inprocKeyRes.Value().WriteString(kThreadingModelValueName, kThreadingModelValue);
        if (FAILED(hr))
        {
            GP_LOG_ERROR("registration", "write ThreadingModel failed: hr=0x{:08X}", static_cast<uint32_t>(hr));
            return hr;
        }

        // 2. 写入 ShellServiceObjects\{CLSID_GlassLoaderShellService}：AutoStart（空 REG_SZ）及描述默认值
        const std::wstring ssoRel = JoinRegistrySubPath(kSsoRootRelativePath, clsidStr);
        const std::wstring ssoPath = JoinRegistrySubPath(root.subKeyPrefix, ssoRel);
        auto ssoKeyRes = RegKey::Create(root.rootKey, ssoPath, KEY_WRITE, RegView::Force64);
        if (ssoKeyRes.Failed())
        {
            GP_LOG_ERROR("registration", "create ShellServiceObjects key failed: hr=0x{:08X}",
                         static_cast<uint32_t>(ssoKeyRes.Error()));
            return ssoKeyRes.Error();
        }

        hr = ssoKeyRes.Value().WriteString(L"", kLoaderDescription);
        if (FAILED(hr))
        {
            GP_LOG_ERROR("registration", "write ShellServiceObjects description failed: hr=0x{:08X}",
                         static_cast<uint32_t>(hr));
            return hr;
        }

        hr = ssoKeyRes.Value().WriteString(kAutoStartValueName, L"");
        if (FAILED(hr))
        {
            GP_LOG_ERROR("registration", "write AutoStart value failed: hr=0x{:08X}", static_cast<uint32_t>(hr));
            return hr;
        }

        GP_LOG_INFO("registration", "register loader ok: dll='{}'", trimmedPath);
        return S_OK;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

HRESULT UnregisterLoader(const RegistryRoot& root) noexcept
{
    if (root.rootKey == nullptr)
    {
        return E_INVALIDARG;
    }

    const HRESULT elevHr = CheckElevationIfRequired(root);
    if (FAILED(elevHr))
    {
        return elevHr;
    }

    try
    {
        const std::wstring clsidStr = FormatLoaderClsid();
        if (clsidStr.empty())
        {
            return E_OUTOFMEMORY;
        }

        const HRESULT ssoHr = DeleteKeyTreeIfExists(root, kSsoRootRelativePath, clsidStr);
        const HRESULT clsidHr = DeleteKeyTreeIfExists(root, kClsidRootRelativePath, clsidStr);

        if (FAILED(ssoHr))
        {
            GP_LOG_ERROR("registration", "delete ShellServiceObjects key failed: hr=0x{:08X}",
                         static_cast<uint32_t>(ssoHr));
            return ssoHr;
        }
        if (FAILED(clsidHr))
        {
            GP_LOG_ERROR("registration", "delete CLSID key failed: hr=0x{:08X}", static_cast<uint32_t>(clsidHr));
            return clsidHr;
        }

        GP_LOG_INFO("registration", "unregister loader ok");
        return S_OK;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

} // namespace gp::services::registration
