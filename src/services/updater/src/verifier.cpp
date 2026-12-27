#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/services/updater/verifier.h>

#include "internal.h"

// clang-format off
#include <bcrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <mscat.h>
#include <wil/resource.h>
#include <wil/result.h>
// clang-format on

#include <algorithm>
#include <array>

namespace gp::services::updater
{
namespace
{
using Digest = std::array<BYTE, 32>;

template <class Char> std::basic_string<Char> Hex(const Digest& digest)
{
    constexpr char kDigits[] = "0123456789ABCDEF";
    std::basic_string<Char> result;
    result.reserve(digest.size() * 2);
    for (const auto byte : digest)
    {
        result.push_back(kDigits[byte >> 4]);
        result.push_back(kDigits[byte & 15]);
    }
    return result;
}

bool Invalid(std::wstring_view text) noexcept
{
    return text.empty() || text.find(L'\0') != std::wstring_view::npos;
}

HRESULT VerifyTrust(WINTRUST_DATA& data, std::wstring_view expected)
{
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_DISABLE_MD2_MD4;
    if (data.dwUnionChoice == WTD_CHOICE_FILE)
        data.dwProvFlags |= WTD_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;

    const auto cleanup = base::core::MakeScopeExit([&]() noexcept {
        data.dwStateAction = WTD_STATEACTION_CLOSE;
        ::WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    });

    const LONG status = ::WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
    // WinVerifyTrust 返回 LONG，只有零表示通过。
    if (status != ERROR_SUCCESS)
        return status < 0 ? status : TRUST_E_SUBJECT_NOT_TRUSTED;

    // 使用刚刚验证的主签名叶证书，不能另行枚举文件中的证书或时间戳签名。
    auto* provider = ::WTHelperProvDataFromStateData(data.hWVTStateData);
    auto* signer = provider ? ::WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
    auto* leaf = signer ? ::WTHelperGetProvCertFromChain(signer, 0) : nullptr;
    if (!leaf || !leaf->pCert)
        return TRUST_E_NOSIGNATURE;

    char cn[] = szOID_COMMON_NAME;
    const DWORD size = ::CertGetNameStringW(leaf->pCert, CERT_NAME_ATTR_TYPE, 0, cn, nullptr, 0);
    if (size <= 1 || size - 1 != expected.size())
        return TRUST_E_SUBJECT_NOT_TRUSTED;

    std::wstring name(size, L'\0');
    if (::CertGetNameStringW(leaf->pCert, CERT_NAME_ATTR_TYPE, 0, cn, name.data(), size) != size)
        return TRUST_E_SUBJECT_NOT_TRUSTED;
    name.pop_back();
    return base::core::EqualsIgnoreCase(name, expected) ? S_OK : TRUST_E_SUBJECT_NOT_TRUSTED;
}

// 部分 Windows 系统 EXE 仅有系统目录签名。安装包必须有嵌入签名，不走此路径。
HRESULT VerifyCatalog(const wchar_t* path, HANDLE file, std::wstring_view expected)
{
    wil::unique_hcatadmin admin;
    RETURN_IF_WIN32_BOOL_FALSE(
        ::CryptCATAdminAcquireContext2(admin.put(), nullptr, BCRYPT_SHA256_ALGORITHM, nullptr, 0));
    Digest digest{};
    DWORD size = static_cast<DWORD>(digest.size());
    RETURN_IF_WIN32_BOOL_FALSE(::CryptCATAdminCalcHashFromFileHandle2(admin.get(), file, &size, digest.data(), 0));
    if (size != digest.size())
        return TRUST_E_BAD_DIGEST;
    const auto catalog = ::CryptCATAdminEnumCatalogFromHash(admin.get(), digest.data(), size, 0, nullptr);
    if (!catalog)
        return TRUST_E_NOSIGNATURE;
    const auto release =
        base::core::MakeScopeExit([&]() noexcept { ::CryptCATAdminReleaseCatalogContext(admin.get(), catalog, 0); });
    CATALOG_INFO info{};
    info.cbStruct = sizeof(info);
    RETURN_IF_WIN32_BOOL_FALSE(::CryptCATCatalogInfoFromContext(catalog, &info, 0));

    const auto tag = Hex<wchar_t>(digest);
    WINTRUST_CATALOG_INFO member{};
    member.cbStruct = sizeof(member);
    member.pcwszCatalogFilePath = info.wszCatalogFile;
    member.pcwszMemberTag = tag.c_str();
    member.pcwszMemberFilePath = path;
    member.hMemberFile = file;
    member.hCatAdmin = admin.get();
    member.pbCalculatedFileHash = digest.data();
    member.cbCalculatedFileHash = size;
    WINTRUST_DATA data{};
    data.dwUnionChoice = WTD_CHOICE_CATALOG;
    data.pCatalog = &member;
    return VerifyTrust(data, expected);
}
} // namespace

HRESULT VerifyFileSha256(std::wstring_view filePath, std::string_view expectedHex) noexcept
try
{
    if (Invalid(filePath) || !detail::IsSha256(expectedHex))
        return E_INVALIDARG;
    wil::unique_hfile file(::CreateFileW(std::wstring(filePath).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                         OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    RETURN_LAST_ERROR_IF(!file);

    wil::unique_bcrypt_hash hash;
    RETURN_IF_NTSTATUS_FAILED(::BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, hash.put(), nullptr, 0, nullptr, 0, 0));
    std::array<BYTE, 64 * 1024> buffer;
    for (;;)
    {
        DWORD read = 0;
        RETURN_IF_WIN32_BOOL_FALSE(
            ::ReadFile(file.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr));
        if (!read)
            break;
        RETURN_IF_NTSTATUS_FAILED(::BCryptHashData(hash.get(), buffer.data(), read, 0));
    }
    Digest digest{};
    RETURN_IF_NTSTATUS_FAILED(::BCryptFinishHash(hash.get(), digest.data(), static_cast<ULONG>(digest.size()), 0));
    const auto actual = Hex<char>(digest);
    return std::equal(actual.begin(), actual.end(), expectedHex.begin(),
                      [](char a, char b) { return a == b || (b >= 'a' && b <= 'f' && a == b - 'a' + 'A'); })
               ? S_OK
               : TRUST_E_BAD_DIGEST;
}
CATCH_RETURN()

HRESULT VerifyAuthenticodeSignature(std::wstring_view filePath, std::wstring_view expectedSubjectName) noexcept
try
{
    if (Invalid(filePath) || Invalid(expectedSubjectName))
        return E_INVALIDARG;
    const std::wstring path(filePath);
    wil::unique_hfile file(
        ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    RETURN_LAST_ERROR_IF(!file);
    WINTRUST_FILE_INFO info{};
    info.cbStruct = sizeof(info);
    info.pcwszFilePath = path.c_str();
    info.hFile = file.get();
    WINTRUST_DATA data{};
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &info;
    const HRESULT hr = VerifyTrust(data, expectedSubjectName);
    if (hr == TRUST_E_NOSIGNATURE && base::core::EndsWithIgnoreCase(path, L".exe"))
        return VerifyCatalog(path.c_str(), file.get(), expectedSubjectName);
    return hr;
}
CATCH_RETURN()
} // namespace gp::services::updater
