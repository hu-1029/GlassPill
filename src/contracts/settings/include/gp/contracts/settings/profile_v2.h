#pragma once

#include <gp/base/config/backend.h>
#include <gp/contracts/settings/schema.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace gp::contracts::settings
{
// 清单版本与注册表 SchemaVersion 独立。每条记录只描述一个模块在一个屏幕上的输入。
inline constexpr uint32_t kProfileSchema = 2U;
inline constexpr uint32_t kMaxProfileBytes = 65536U;
inline constexpr HRESULT kInvalidProfile = HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
inline constexpr HRESULT kProfileVersionMismatch = HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);

struct ProfileCapabilities
{
    uint64_t required = 0;
    uint64_t optional = 0;
    bool operator==(const ProfileCapabilities&) const = default;
};

// 按内容摘要引用资源。这里只传值，不打开文件或持有设备。
using ProfileResource = std::array<uint8_t, 32>;

struct ProfileV2
{
    uint32_t schema = kProfileSchema;
    uint32_t module = 0; // 0 专用于只读旧快照，不能作为提交目标。
    uint64_t revision = 0;
    uint64_t display = 0; // 0 为全局，非零为稳定的屏幕键。
    ProfileCapabilities capabilities;
    std::vector<ProfileResource> resources;
    // 模块内按正整数编号的惰性字段。未知值逐字节保留，绝不能据此授予能力。
    std::map<uint32_t, std::vector<uint8_t>> optionalFields;
    bool operator==(const ProfileV2&) const = default;
};

namespace profile_detail
{
// 只传固定宽度无符号整数和摘要，不复制容器、指针或结构体填充。
static_assert(std::endian::native == std::endian::little);
template <class T> inline void Append(std::vector<uint8_t>& bytes, const T& value)
{
    static_assert(std::is_unsigned_v<T> || std::is_same_v<T, ProfileResource>);
    const auto offset = bytes.size();
    bytes.resize(offset + sizeof(T));
    std::memcpy(bytes.data() + offset, &value, sizeof(T));
}

template <class T> [[nodiscard]] bool Take(std::span<const uint8_t>& bytes, T& value) noexcept
{
    static_assert(std::is_unsigned_v<T> || std::is_same_v<T, ProfileResource>);
    if (bytes.size() < sizeof(T))
        return false;
    std::memcpy(&value, bytes.data(), sizeof(T));
    bytes = bytes.subspan(sizeof(T));
    return true;
}

inline constexpr uint32_t kHeaderBytes = 48U;

// 校验所有构造路径，禁止直接构造的对象绕过读入上限。
[[nodiscard]] inline gp::Result<uint32_t> Size(const ProfileV2& profile) noexcept
{
    if (profile.schema != kProfileSchema)
        return gp::Fail(kProfileVersionMismatch);
    if ((profile.capabilities.required & profile.capabilities.optional) != 0 ||
        profile.resources.size() > (kMaxProfileBytes - kHeaderBytes) / sizeof(ProfileResource) ||
        (profile.module == 0 && (profile.capabilities != ProfileCapabilities{} || !profile.resources.empty())))
        return gp::Fail(kInvalidProfile);

    size_t size = kHeaderBytes + profile.resources.size() * sizeof(ProfileResource);
    for (const auto& [id, value] : profile.optionalFields)
    {
        constexpr size_t overhead = 2 * sizeof(uint32_t);
        if (id == 0 || size + overhead > kMaxProfileBytes || value.size() > kMaxProfileBytes - size - overhead)
            return gp::Fail(kInvalidProfile);
        size += overhead + value.size();
    }
    return gp::Ok(static_cast<uint32_t>(size));
}
} // namespace profile_detail

// 编码只生成独立字节串，不代表获得写入许可。
[[nodiscard]] inline gp::Result<std::vector<uint8_t>> SerializeProfile(const ProfileV2& profile) noexcept
try
{
    using profile_detail::Append;
    const auto size = profile_detail::Size(profile);
    GP_RETURN_IF_FAILED_RESULT(size);
    std::vector<uint8_t> bytes;
    bytes.reserve(size.Value());
    Append(bytes, profile.schema);
    Append(bytes, size.Value());
    Append(bytes, profile.revision);
    Append(bytes, profile.module);
    Append(bytes, static_cast<uint32_t>(profile.resources.size()));
    Append(bytes, profile.display);
    Append(bytes, profile.capabilities.required);
    Append(bytes, profile.capabilities.optional);
    for (const auto& resource : profile.resources)
        Append(bytes, resource);
    for (const auto& [id, value] : profile.optionalFields)
    {
        Append(bytes, id);
        Append(bytes, static_cast<uint32_t>(value.size()));
        bytes.insert(bytes.end(), value.begin(), value.end());
    }
    return gp::Ok(std::move(bytes));
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}

// 失败不返回部分对象。先检查版本和长度，再分配资源。字段编号严格递增，避免歧义。
[[nodiscard]] inline gp::Result<ProfileV2> DeserializeProfile(std::span<const uint8_t> bytes) noexcept
try
{
    using profile_detail::Take;
    ProfileV2 profile;
    const size_t total = bytes.size();
    uint32_t length = 0;
    uint32_t count = 0;
    if (!Take(bytes, profile.schema))
        return gp::Fail(kInvalidProfile);
    if (profile.schema != kProfileSchema)
        return gp::Fail(kProfileVersionMismatch);
    if (!Take(bytes, length) || length != total || length > kMaxProfileBytes || !Take(bytes, profile.revision) ||
        !Take(bytes, profile.module) || !Take(bytes, count) || !Take(bytes, profile.display) ||
        !Take(bytes, profile.capabilities.required) || !Take(bytes, profile.capabilities.optional) ||
        count > bytes.size() / sizeof(ProfileResource))
        return gp::Fail(kInvalidProfile);
    profile.resources.resize(count);
    for (auto& resource : profile.resources)
        if (!Take(bytes, resource))
            return gp::Fail(kInvalidProfile);
    uint32_t previous = 0;
    while (!bytes.empty())
    {
        uint32_t id = 0;
        uint32_t size = 0;
        if (!Take(bytes, id) || id <= previous || !Take(bytes, size) || size > bytes.size())
            return gp::Fail(kInvalidProfile);
        const auto data = bytes.first(size);
        profile.optionalFields[id].assign(data.begin(), data.end());
        bytes = bytes.subspan(size);
        previous = id;
    }
    GP_RETURN_IF_FAILED_RESULT(profile_detail::Size(profile));
    return gp::Ok(std::move(profile));
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}

// 由旧格式的读取方提供稳定编号和键名。只投影明确选择的键，不枚举或导出整个用户配置。
struct LegacyProfileKey
{
    uint32_t id;
    std::wstring_view section;
    std::wstring_view key;
};

namespace profile_detail
{
[[nodiscard]] inline gp::Result<uint32_t> ReadRoot(const base::config::IConfigBackend& backend,
                                                   std::wstring_view key) noexcept
{
    const auto result = backend.Read(L"", key);
    GP_RETURN_IF_FAILED_RESULT(result);
    if (const auto* number = std::get_if<uint32_t>(&result.Value()))
        return gp::Ok(*number);
    return gp::Fail(kInvalidProfile);
}
} // namespace profile_detail

// v1.0 与精简版共用版本 1。仅暂存注册表原始类型与值，不调用迁移器，不解释功能开关或旧枚举。
[[nodiscard]] inline gp::Result<ProfileV2> ReadLegacyProfile(const base::config::IConfigBackend& backend,
                                                             std::span<const LegacyProfileKey> keys) noexcept
try
{
    const auto schema = profile_detail::ReadRoot(backend, kSchemaVersionKey);
    GP_RETURN_IF_FAILED_RESULT(schema);
    if (schema.Value() != 1U)
        return gp::Fail(kProfileVersionMismatch);

    const auto revision = profile_detail::ReadRoot(backend, L"Revision");
    constexpr HRESULT missing = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    if (revision.Failed() && revision.Error() != missing)
        return gp::Fail(revision.Error());

    ProfileV2 snapshot;
    snapshot.revision = revision.ValueOr(0U);
    size_t remaining = kMaxProfileBytes - profile_detail::kHeaderBytes;
    uint32_t previous = 0;
    for (const auto& field : keys)
    {
        // 即使某个键缺失，也不能将同一编号解释成另一键。
        if (field.id <= previous || field.key.empty())
            return gp::Fail(E_INVALIDARG);
        previous = field.id;
        const auto raw = backend.Read(field.section, field.key);
        if (raw.Error() == missing)
            continue;
        GP_RETURN_IF_FAILED_RESULT(raw);
        constexpr size_t overhead = 3 * sizeof(uint32_t); // 字段编号、长度、注册表类型
        if (remaining < overhead)
            return gp::Fail(kInvalidProfile);
        remaining -= overhead;
        auto& bytes = snapshot.optionalFields[field.id];
        if (const auto* text = std::get_if<std::wstring>(&raw.Value()))
        {
            static_assert(sizeof(wchar_t) == 2);
            if (text->size() > remaining / sizeof(wchar_t))
                return gp::Fail(kInvalidProfile);
            profile_detail::Append(bytes, static_cast<uint32_t>(REG_SZ));
            const size_t length = text->size() * sizeof(wchar_t);
            bytes.resize(sizeof(uint32_t) + length);
            std::memcpy(bytes.data() + sizeof(uint32_t), text->data(), length);
            remaining -= length;
        }
        else
        {
            if (remaining < sizeof(uint32_t))
                return gp::Fail(kInvalidProfile);
            // 内存后端保留 bool 和 int32_t，按实际注册表后端的 DWORD 表示归一。
            uint32_t number = 0;
            if (const auto* value = std::get_if<uint32_t>(&raw.Value()))
                number = *value;
            else if (const auto* signedValue = std::get_if<int32_t>(&raw.Value()))
                number = static_cast<uint32_t>(*signedValue);
            else if (const auto* flag = std::get_if<bool>(&raw.Value()))
                number = *flag ? 1U : 0U;
            else
                return gp::Fail(kInvalidProfile);
            profile_detail::Append(bytes, static_cast<uint32_t>(REG_DWORD));
            profile_detail::Append(bytes, number);
            remaining -= sizeof(uint32_t);
        }
    }
    return gp::Ok(std::move(snapshot));
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}
} // namespace gp::contracts::settings
