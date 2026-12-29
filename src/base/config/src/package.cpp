#include <gp/base/config/package.h>

#include <algorithm>
#include <bcrypt.h>
#include <cstring>
#include <set>
#include <string_view>
#include <utility>

namespace gp::base::config
{
namespace
{
constexpr uint32_t kMagic = 0x4B505047; // GPPK
constexpr uint32_t kBodyLimit = 65536;
constexpr uint32_t kLabelLimit = 256;
constexpr uint32_t kLicenseLimit = 4096;
constexpr uint32_t kPathLimit = 160;

bool Label(std::string_view value)
{
    return value.find_first_not_of(' ') != value.npos &&
           std::none_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; }) &&
           ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr,
                                 0) > 0;
}

// 资源名只有一种拼写，禁止盘符、设备别名、ADS、短文件名和尾点等 Windows 别名。
bool AssetPath(std::string_view path)
{
    if (!path.ends_with(".rgba"))
        return false;
    path.remove_suffix(5);
    for (;;)
    {
        const auto end = path.find('/');
        const auto part = path.substr(0, end);
        if (part.empty() || part.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != part.npos ||
            part == "con" || part == "aux" || part == "prn" || part == "nul" ||
            (part.size() == 4 && (part.starts_with("com") || part.starts_with("lpt")) && part[3] >= '0' &&
             part[3] <= '9'))
            return false;
        if (end == path.npos)
            return true;
        path.remove_prefix(end + 1);
    }
}

struct Budget
{
    size_t remaining = kPayloadLimit;
    std::set<std::string> names;
    std::set<PackageDigest> digests;

    HRESULT Check(size_t length)
    {
        if (length > remaining)
            return kPackageTooLarge;
        remaining -= length;
        return S_OK;
    }

    HRESULT Asset(const PackageAsset& asset)
    {
        if (!AssetPath(asset.path) || !names.insert(asset.path).second || !digests.insert(asset.digest).second)
            return kBadPackage;
        const auto digest = ImageDigest(asset.rgba);
        if (!digest)
            return digest.Error();
        return digest.Value() == asset.digest ? S_OK : HRESULT_FROM_WIN32(ERROR_CRC);
    }
};

struct Reader
{
    std::span<const uint8_t> bytes;

    bool Take(void* dest, size_t count)
    {
        if (count > bytes.size())
            return false;
        if (count)
            std::memcpy(dest, bytes.data(), count);
        bytes = bytes.subspan(count);
        return true;
    }

    bool Number(uint32_t& value)
    {
        return Take(&value, sizeof(value));
    }

    bool Text(std::string& text, size_t limit, bool optional = false)
    {
        uint32_t length = 0;
        if (!Number(length) || length > limit || length > bytes.size())
            return false;
        text.resize(length);
        return Take(text.data(), length) && ((optional && !length) || Label(text));
    }

    HRESULT Body(PackageBytes& body, size_t limit, Budget& budget)
    {
        uint32_t length = 0;
        if (!Number(length) || !length)
            return kBadPackage;
        if (length > limit || FAILED(budget.Check(length)))
            return kPackageTooLarge;
        if (length > bytes.size())
            return kBadPackage;
        body.assign(bytes.begin(), bytes.begin() + length);
        bytes = bytes.subspan(length);
        return S_OK;
    }
};

struct Writer
{
    PackageBytes bytes;
    void Number(uint32_t value)
    {
        const auto* start = reinterpret_cast<const uint8_t*>(&value);
        bytes.insert(bytes.end(), start, start + sizeof(value));
    }
    template <class T> void Block(const T& value)
    {
        Number(static_cast<uint32_t>(value.size()));
        bytes.insert(bytes.end(), value.begin(), value.end());
    }
};
} // namespace

gp::Result<PackageDigest> ImageDigest(std::span<const uint8_t> rgba) noexcept
{
    // 不调用图片解码器。只接受魔数、宽高及精确长度的直排像素，不允许尾随数据。
    if (rgba.size() > kImageLimit)
        return gp::Fail(kPackageTooLarge);
    Reader reader{rgba};
    uint32_t magic = 0, width = 0, height = 0;
    if (!reader.Number(magic) || magic != 0x41424752 || !reader.Number(width) || !reader.Number(height) || !width ||
        width > 4096 || !height || height > 4096 || reader.bytes.size() != width * height * 4U)
        return gp::Fail(kBadPackage);
    PackageDigest digest{};
    const auto status = ::BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(rgba.data()),
                                     static_cast<ULONG>(rgba.size()), digest.data(), static_cast<ULONG>(digest.size()));
    if (status < 0)
        return gp::Fail(HRESULT_FROM_NT(status));
    return gp::Ok(digest);
}

gp::Result<PackageBytes> EncodePackage(const DataPackage& package) noexcept
try
{
    if (package.records.size() > kRecordLimit || package.assets.size() > kAssetLimit)
        return gp::Fail(kPackageTooLarge);
    if (package.records.empty() || package.author.size() > kLabelLimit || package.license.size() > kLicenseLimit ||
        !Label(package.author) || !Label(package.license))
        return gp::Fail(kBadPackage);
    Writer writer;
    writer.Number(kMagic);
    writer.Number(kPackageVersion);
    writer.Number(static_cast<uint32_t>(package.records.size()));
    writer.Number(static_cast<uint32_t>(package.assets.size()));
    writer.Block(package.author);
    writer.Block(package.license);
    Budget budget;
    for (const auto& record : package.records)
    {
        if (record.font.size() > kLabelLimit || (!record.font.empty() && !Label(record.font)) || record.body.empty())
            return gp::Fail(kBadPackage);
        if (record.body.size() > kBodyLimit || FAILED(budget.Check(record.body.size())))
            return gp::Fail(kPackageTooLarge);
        writer.Number(record.required ? 1U : 0U);
        writer.Block(record.font);
        writer.Block(record.body);
    }
    for (const auto& asset : package.assets)
    {
        if (asset.path.size() > kPathLimit)
            return gp::Fail(kBadPackage);
        if (FAILED(budget.Check(asset.rgba.size())))
            return gp::Fail(kPackageTooLarge);
        const auto hr = budget.Asset(asset);
        if (FAILED(hr))
            return gp::Fail(hr);
        writer.Block(asset.path);
        writer.bytes.insert(writer.bytes.end(), asset.digest.begin(), asset.digest.end());
        writer.Block(asset.rgba);
    }
    if (writer.bytes.size() > kPackageLimit)
        return gp::Fail(kPackageTooLarge);
    return gp::Ok(std::move(writer.bytes));
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}

gp::Result<DataPackage> DecodePackage(std::span<const uint8_t> bytes) noexcept
try
{
    if (bytes.size() > kPackageLimit)
        return gp::Fail(kPackageTooLarge);
    Reader reader{bytes};
    DataPackage package;
    uint32_t magic = 0, version = 0, records = 0, assets = 0;
    if (!reader.Number(magic) || magic != kMagic || !reader.Number(version))
        return gp::Fail(kBadPackage);
    if (version != kPackageVersion)
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    if (!reader.Number(records) || !records || !reader.Number(assets))
        return gp::Fail(kBadPackage);
    if (records > kRecordLimit || assets > kAssetLimit)
        return gp::Fail(kPackageTooLarge);
    if (!reader.Text(package.author, kLabelLimit) || !reader.Text(package.license, kLicenseLimit))
        return gp::Fail(kBadPackage);

    Budget budget;
    for (uint32_t i = 0; i < records; ++i)
    {
        auto& record = package.records.emplace_back();
        uint32_t required = 0;
        if (!reader.Number(required) || required > 1 || !reader.Text(record.font, kLabelLimit, true))
            return gp::Fail(kBadPackage);
        record.required = required != 0;
        const auto hr = reader.Body(record.body, kBodyLimit, budget);
        if (FAILED(hr))
            return gp::Fail(hr);
    }
    for (uint32_t i = 0; i < assets; ++i)
    {
        auto& asset = package.assets.emplace_back();
        if (!reader.Text(asset.path, kPathLimit) || !reader.Take(asset.digest.data(), asset.digest.size()))
            return gp::Fail(kBadPackage);
        auto hr = reader.Body(asset.rgba, kImageLimit, budget);
        if (SUCCEEDED(hr))
            hr = budget.Asset(asset);
        if (FAILED(hr))
            return gp::Fail(hr);
    }
    if (!reader.bytes.empty())
        return gp::Fail(kBadPackage);
    return gp::Ok(std::move(package));
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}
} // namespace gp::base::config
