#pragma once

#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace gp::base::config
{
// 只识别无压缩、内嵌资源的本地数据包。记录正文由上层契约解释。
inline constexpr uint32_t kPackageVersion = 1;
inline constexpr uint32_t kPackageLimit = 12U << 20;
inline constexpr uint32_t kPayloadLimit = 8U << 20;
inline constexpr uint32_t kImageLimit = 4U << 20;
inline constexpr uint32_t kRecordLimit = 64;
inline constexpr uint32_t kAssetLimit = 128;
inline constexpr uint32_t kPackageLabelLimit = 256;
inline constexpr uint32_t kPackageLicenseLimit = 4096;
inline constexpr uint32_t kPackagePathLimit = 160;
inline constexpr HRESULT kBadPackage = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
inline constexpr HRESULT kPackageTooLarge = HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);

using PackageBytes = std::vector<uint8_t>;
using PackageDigest = std::array<uint8_t, 32>;

struct PackageAsset
{
    std::string path;
    PackageDigest digest{};
    PackageBytes rgba;
    bool operator==(const PackageAsset&) const = default;
};

struct PackageRecord
{
    bool required = false;
    std::string font;
    PackageBytes body;
    bool operator==(const PackageRecord&) const = default;
};

struct DataPackage
{
    std::string author;
    std::string license;
    std::vector<PackageRecord> records;
    std::vector<PackageAsset> assets;
    bool operator==(const DataPackage&) const = default;
};

[[nodiscard]] gp::Result<PackageDigest> ImageDigest(std::span<const uint8_t> rgba) noexcept;
[[nodiscard]] gp::Result<PackageBytes> EncodePackage(const DataPackage& package) noexcept;
[[nodiscard]] gp::Result<DataPackage> DecodePackage(std::span<const uint8_t> bytes) noexcept;
} // namespace gp::base::config
