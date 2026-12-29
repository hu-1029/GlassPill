#pragma once

#include <gp/contracts/settings/profile_capabilities.h>

#include <bit>
#include <cstdint>
#include <span>
#include <type_traits>

namespace gp::contracts::settings
{
// 独立于旧任务栏枚举。只共享参数，设备、窗口、画刷与时间源由各自进程持有。
enum class VisualMaterial : uint32_t
{
    Solid = 0,
    Backdrop = 1,
    Displacement = 2
};

inline constexpr uint32_t kVisualVersion = 1;
struct VisualSpec
{
    uint32_t version = kVisualVersion;
    uint32_t size = 32;
    uint32_t durationUs = 150000;
    uint32_t decay = 0; // 0 为三次缓出，1 至 32 为归一化临界阻尼的衰减系数。
    uint32_t tintArgb = 0xFF000000U;
    VisualMaterial material = VisualMaterial::Solid;
    uint32_t radius256 = 0; // 以 1/256 DIP 为单位，在绘制时按实际尺寸限幅。
    uint32_t displacement256 = 0;
    bool operator==(const VisualSpec&) const = default;
};

static_assert(sizeof(VisualSpec) == 32 && std::is_standard_layout_v<VisualSpec> &&
              std::is_trivially_copyable_v<VisualSpec>);

[[nodiscard]] constexpr HRESULT ValidateVisualSpec(const VisualSpec& spec) noexcept
{
    if (spec.version != kVisualVersion || spec.size != sizeof(VisualSpec))
        return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (spec.material > VisualMaterial::Displacement || spec.durationUs > 10000000 || spec.decay > 32 ||
        spec.radius256 > 4096U * 256 || spec.displacement256 > 256U * 256 ||
        (spec.material != VisualMaterial::Displacement && spec.displacement256))
        return E_INVALIDARG;
    return S_OK;
}

// 能力位由各模块分配，不能由清单授予。两个效果分别探测，位移还须有可用输入源。
struct VisualPolicy
{
    uint64_t backdropBit = 0;
    uint64_t displacementBit = 0;
    bool sourceAvailable = false;
    bool reduceMotion = false;
    bool highContrast = false;
    uint32_t systemBackground = 0xFF000000U;
};

struct VisualPlan
{
    VisualSpec effective;
    ProfileAssessment assessment;
};

[[nodiscard]] inline gp::Result<VisualPlan> ResolveVisualSpec(const VisualSpec& request, const VisualPolicy& policy,
                                                              const ProfileTarget& target,
                                                              std::span<const CapabilityProbe> probes) noexcept
{
    const auto hr = ValidateVisualSpec(request);
    if (FAILED(hr))
        return gp::Fail(hr);
    const auto backdrop = policy.backdropBit;
    const auto displacement = policy.displacementBit;
    if ((backdrop && !std::has_single_bit(backdrop)) || (displacement && !std::has_single_bit(displacement)) ||
        (backdrop & displacement))
        return gp::Fail(E_INVALIDARG);

    ProfileV2 query;
    query.module = target.module;
    query.display = target.display;
    if (request.material != VisualMaterial::Solid)
        query.capabilities.optional = backdrop;
    if (request.material == VisualMaterial::Displacement)
        query.capabilities.optional |= displacement;
    const auto result = AssessProfile(query, target, backdrop | displacement, probes);
    GP_RETURN_IF_FAILED_RESULT(result);
    VisualPlan plan{request, result.Value()};
    auto& spec = plan.effective;
    const auto verified = plan.assessment.verified;
    if (spec.material == VisualMaterial::Displacement &&
        (!(verified & displacement) || !policy.sourceAvailable || policy.reduceMotion))
        spec.material = VisualMaterial::Backdrop;
    if ((spec.material == VisualMaterial::Backdrop && !(verified & backdrop)) || policy.highContrast)
        spec.material = VisualMaterial::Solid;
    if (spec.material != VisualMaterial::Displacement)
        spec.displacement256 = 0;
    if (policy.highContrast)
        spec.tintArgb = policy.systemBackground;
    if (spec.material == VisualMaterial::Solid)
        spec.tintArgb |= 0xFF000000U;
    if (policy.reduceMotion || policy.highContrast ||
        (request.material != VisualMaterial::Solid && spec.material == VisualMaterial::Solid))
        spec.durationUs = 0;
    return gp::Ok(plan);
}
} // namespace gp::contracts::settings
