#pragma once

#include <gp/services/updater/manifest.h>

#include <functional>
#include <stop_token>

namespace gp::services::updater::detail
{
inline constexpr size_t kManifestLimit = 1024 * 1024;
inline constexpr uint64_t kPackageLimit = 1024ULL * 1024 * 1024;
inline constexpr HRESULT kCancelled = HRESULT_FROM_WIN32(ERROR_CANCELLED);

inline bool IsSha256(std::string_view hex) noexcept
{
    return hex.size() == 64 && hex.find_first_not_of("0123456789abcdefABCDEF") == std::string_view::npos;
}

Result<UpdateManifest> DecodeProof(std::string_view proof) noexcept;
HRESULT CheckProof(std::string_view proof, const UpdatePackage& package, FileVersion version) noexcept;
bool IsHttps(std::wstring_view url) noexcept;

inline bool IsValidPackage(const UpdatePackage& package) noexcept
{
    return package.sizeBytes > 0 && package.sizeBytes <= kPackageLimit && IsSha256(package.sha256) &&
           IsHttps(package.url);
}

using Sink = std::function<HRESULT(std::string_view)>;
HRESULT GetHttps(std::wstring_view url, const Sink& sink, std::stop_token token);
} // namespace gp::services::updater::detail
