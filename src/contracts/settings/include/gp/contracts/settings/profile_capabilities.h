#pragma once

#include <gp/contracts/settings/profile_v2.h>

namespace gp::contracts::settings
{
// 构建修订、架构、视图、屏幕或适配器改变，旧证据不可复用。
struct ProfileTarget
{
    uint32_t module = 0;
    uint32_t build = 0;
    uint32_t buildRevision = 0;
    uint32_t architecture = 0;
    uint32_t view = 0;
    uint32_t adapterVersion = 0;
    uint64_t display = 0;
    bool operator==(const ProfileTarget&) const = default;
};

enum class ProbeOutcome : uint32_t
{
    Failed = 0,
    Unsupported = 1,
    Verified = 2
};

// 由探测方持有。每个目标与单一能力位只保留当前结论，禁止从清单反序列化出授权。
struct CapabilityProbe
{
    ProfileTarget target;
    uint64_t capability = 0;
    ProbeOutcome outcome = ProbeOutcome::Failed;
    uint64_t evidence = 0;
    uint64_t fallback = 0;
};

struct ProfileAssessment
{
    uint64_t verified = 0;
    uint64_t unsupported = 0;
    uint64_t failed = 0;
    uint64_t unknown = 0;
    uint64_t unprobed = 0;
    uint64_t missingRequired = 0;
    uint64_t missingOptional = 0;
};

// 预览只计算差异。当前模块声明的能力与当前探测证据缺一不可，替代项不抵扣必需能力。
[[nodiscard]] inline gp::Result<ProfileAssessment> AssessProfile(const ProfileV2& profile, const ProfileTarget& target,
                                                                 uint64_t known,
                                                                 std::span<const CapabilityProbe> probes) noexcept
{
    GP_RETURN_IF_FAILED_RESULT(profile_detail::Size(profile));
    if (profile.module == 0)
        return gp::Fail(E_ACCESSDENIED);
    if (target.module != profile.module || target.display != profile.display || !target.build || !target.architecture ||
        !target.view || !target.adapterVersion)
        return gp::Fail(E_INVALIDARG);

    ProfileAssessment result;
    const auto requested = profile.capabilities.required | profile.capabilities.optional;
    result.unknown = requested & ~known;
    result.unprobed = requested & known;
    for (const auto& probe : probes)
    {
        if (probe.target != target)
            continue;
        const auto bit = probe.capability;
        if (!std::has_single_bit(bit))
            return gp::Fail(E_INVALIDARG);
        if ((bit & requested & known) == 0)
            continue;
        if ((bit & result.unprobed) == 0)
            return gp::Fail(E_INVALIDARG);
        result.unprobed &= ~bit;
        switch (probe.outcome)
        {
        case ProbeOutcome::Verified:
            if (probe.evidence == 0)
                return gp::Fail(E_INVALIDARG);
            result.verified |= bit;
            break;
        case ProbeOutcome::Unsupported:
            result.unsupported |= bit;
            break;
        case ProbeOutcome::Failed:
            result.failed |= bit;
            break;
        default:
            return gp::Fail(E_INVALIDARG);
        }
    }
    result.missingRequired = profile.capabilities.required & ~result.verified;
    result.missingOptional = profile.capabilities.optional & ~result.verified;
    return gp::Ok(result);
}

// 只作提交前检查，不写入、不递增修订号。提交时重新计算，不能沿用预览时的结论。
[[nodiscard]] inline HRESULT CheckProfileCommit(const ProfileV2& profile, uint32_t currentSchema,
                                                uint64_t currentRevision, const ProfileTarget& target, uint64_t known,
                                                std::span<const CapabilityProbe> probes) noexcept
{
    if (currentSchema != kProfileSchema || profile.schema != kProfileSchema)
        return kProfileVersionMismatch;
    if (profile.revision != currentRevision)
        return HRESULT_FROM_WIN32(ERROR_TRANSACTIONAL_CONFLICT);
    const auto assessment = AssessProfile(profile, target, known, probes);
    if (assessment.Failed())
        return assessment.Error();
    const auto& result = assessment.Value();
    if (result.missingRequired & (result.unknown | result.unsupported))
        return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (result.missingRequired)
        return HRESULT_FROM_WIN32(ERROR_RETRY);
    return S_OK;
}
} // namespace gp::contracts::settings
