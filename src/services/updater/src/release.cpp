#include <gp/base/core/scope.h>
#include <gp/base/os/os_info.h>
#include <gp/services/updater/updater.h>

#include "internal.h"

#include <array>
#include <bcrypt.h>
#include <charconv>
#include <vector>

namespace gp::services::updater
{
namespace
{
// BCRYPT_ECCPUBLIC_BLOB，固定到维护者的更新专用 P-256 密钥。
constexpr std::string_view kPublicKey = "454353312000000006608469DC388A1778D19181445ED2E443DAA6D54CAC9C0D9167088F"
                                        "C26078A1F6D0F582A40D6803F27525BFC7C762F4BEB3EF696C76A81EEBFEC06A58156034";

std::vector<BYTE> DecodeHex(std::string_view hex)
{
    if (hex.empty() || hex.size() % 2 != 0)
        return {};
    std::vector<BYTE> bytes(hex.size() / 2);
    for (auto& byte : bytes)
    {
        const auto [end, error] = std::from_chars(hex.data(), hex.data() + 2, byte, 16);
        if (error != std::errc{} || end != hex.data() + 2)
            return {};
        hex.remove_prefix(2);
    }
    return bytes;
}
} // namespace

Result<UpdateManifest> detail::DecodeProof(std::string_view proof) noexcept
try
{
    // 原始 UTF-8 字节参与签名，避免跨语言 JSON 重排、转义和换行差异。
    const auto split = proof.find(':');
    if (split == std::string_view::npos || split > 65536 || proof.size() - split != 129)
        return Fail(TRUST_E_BAD_DIGEST);
    auto payload = DecodeHex(proof.substr(0, split));
    auto signature = DecodeHex(proof.substr(split + 1));
    auto blob = DecodeHex(kPublicKey);
    if (payload.empty() || signature.size() != 64 || blob.size() != 72)
        return Fail(TRUST_E_BAD_DIGEST);
    std::array<BYTE, 32> hash{};
    BCRYPT_KEY_HANDLE key{};
    if (!BCRYPT_SUCCESS(::BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key,
                                              blob.data(), static_cast<ULONG>(blob.size()), 0)))
        return Fail(E_FAIL);
    const auto cleanup = base::core::MakeScopeExit([&]() noexcept { ::BCryptDestroyKey(key); });
    if (!BCRYPT_SUCCESS(::BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, payload.data(),
                                     static_cast<ULONG>(payload.size()), hash.data(),
                                     static_cast<ULONG>(hash.size()))) ||
        !BCRYPT_SUCCESS(::BCryptVerifySignature(key, nullptr, hash.data(), static_cast<ULONG>(hash.size()),
                                                signature.data(), static_cast<ULONG>(signature.size()), 0)))
        return Fail(TRUST_E_BAD_DIGEST);
    auto result = ParseManifest({reinterpret_cast<const char*>(payload.data()), payload.size()});
    GP_RETURN_IF_FAILED_RESULT(result);
    if (result.Value().channel != "stable")
        return Fail(E_ACCESSDENIED);
    return result;
}
catch (...)
{
    return Fail(E_FAIL);
}

HRESULT detail::CheckProof(std::string_view proof, const UpdatePackage& package, FileVersion version) noexcept
{
    const auto manifest = DecodeProof(proof);
    if (!manifest)
        return manifest.Error();
    const auto os = base::os::QueryOsInfo();
    if (!os)
        return os.Error();
    const auto& data = manifest.Value();
    const auto* native = data.PackageFor(os.Value().nativeMachine);
    return native && version == data.latestVersion && os.Value().build >= data.minOsBuild &&
                   native->url == package.url && native->sizeBytes == package.sizeBytes &&
                   native->sha256 == package.sha256
               ? S_OK
               : TRUST_E_BAD_DIGEST;
}

Result<std::optional<AvailableUpdate>> CheckGitHubRelease(FileVersion current, std::stop_token token) noexcept
try
{
    std::string response;
    const auto hr = detail::GetHttps(
        L"https://api.github.com/repos/hu-1029/GlassPill/releases/latest",
        [&](std::string_view chunk) -> HRESULT {
            if (chunk.size() > detail::kManifestLimit - response.size())
                return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
            response.append(chunk);
            return S_OK;
        },
        token);
    if (FAILED(hr))
        return Fail(hr);
    auto os = base::os::QueryOsInfo();
    GP_RETURN_IF_FAILED_RESULT(os);
    if (token.stop_requested())
        return Fail(detail::kCancelled);
    return ParseGitHubRelease(response, current, os.Value().nativeMachine, os.Value().build);
}
catch (...)
{
    return Fail(E_FAIL);
}
} // namespace gp::services::updater
