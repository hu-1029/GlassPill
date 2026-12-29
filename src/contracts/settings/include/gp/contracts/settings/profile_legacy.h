#pragma once

#include <gp/base/config/backend.h>
#include <gp/contracts/settings/profile_v2.h>
#include <gp/contracts/settings/schema.h>

#include <string>
#include <string_view>
#include <variant>

namespace gp::contracts::settings
{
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
        if (const auto* value = std::get_if<uint32_t>(&raw.Value()))
        {
            if (remaining < sizeof(uint32_t))
                return gp::Fail(kInvalidProfile);
            profile_detail::Append(bytes, static_cast<uint32_t>(REG_DWORD));
            profile_detail::Append(bytes, *value);
            remaining -= sizeof(uint32_t);
        }
        else if (const auto* text = std::get_if<std::wstring>(&raw.Value()))
        {
            static_assert(sizeof(wchar_t) == 2);
            if (text->size() > remaining / sizeof(wchar_t))
                return gp::Fail(kInvalidProfile);
            profile_detail::Append(bytes, static_cast<uint32_t>(REG_SZ));
            for (const wchar_t unit : *text)
                profile_detail::Append(bytes, static_cast<uint16_t>(unit));
            remaining -= text->size() * sizeof(wchar_t);
        }
        else
            return gp::Fail(kInvalidProfile);
    }
    return gp::Ok(std::move(snapshot));
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}
} // namespace gp::contracts::settings
