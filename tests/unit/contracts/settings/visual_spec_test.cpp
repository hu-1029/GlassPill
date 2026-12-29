#include <gp/contracts/settings/visual_spec.h>

#include <gtest/gtest.h>

#include <array>
#include <bit>

namespace
{
using namespace gp::contracts::settings;
constexpr ProfileTarget kTarget{6, 22621, 1, 64, 2, 1, 17};
constexpr VisualPolicy kPolicy{1, 2, true};
constexpr VisualSpec kSpec{1, 32, 300000, 8, 0x80112233U, VisualMaterial::Displacement, 2048, 256};
constexpr std::array<CapabilityProbe, 2> kVerified{
    {{kTarget, 1, ProbeOutcome::Verified, 71, 0}, {kTarget, 2, ProbeOutcome::Verified, 72, 0}}};

TEST(VisualSpecTest, LayoutVersionAndLimits)
{
    const auto words = std::bit_cast<std::array<uint32_t, 8>>(kSpec);
    EXPECT_EQ(words, (std::array<uint32_t, 8>{1, 32, 300000, 8, 0x80112233U, 2, 2048, 256}));
    auto spec = kSpec;
    ++spec.version;
    EXPECT_EQ(ValidateVisualSpec(spec), HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    spec = kSpec;
    --spec.size;
    EXPECT_EQ(ValidateVisualSpec(spec), HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    spec = kSpec;
    spec.decay = 32;
    spec.durationUs = 10000000;
    spec.radius256 = 4096U * 256;
    spec.displacement256 = 256U * 256;
    EXPECT_EQ(ValidateVisualSpec(spec), S_OK);
    ++spec.durationUs;
    EXPECT_EQ(ValidateVisualSpec(spec), E_INVALIDARG);
    spec = kSpec;
    spec.material = VisualMaterial::Solid;
    EXPECT_EQ(ValidateVisualSpec(spec), E_INVALIDARG);
    spec.material = static_cast<VisualMaterial>(3);
    EXPECT_EQ(ValidateVisualSpec(spec), E_INVALIDARG);
}

TEST(VisualSpecTest, VerifiedUnsupportedFailedAndChangedTarget)
{
    auto probes = kVerified;
    const auto full = ResolveVisualSpec(kSpec, kPolicy, kTarget, probes);
    ASSERT_TRUE(full.Ok());
    EXPECT_EQ(full.Value().effective, kSpec);
    probes[1].outcome = ProbeOutcome::Unsupported;
    auto result = ResolveVisualSpec(kSpec, kPolicy, kTarget, probes);
    ASSERT_TRUE(result.Ok());
    EXPECT_EQ(result.Value().assessment.unsupported, 2U);
    EXPECT_EQ(result.Value().effective.material, VisualMaterial::Backdrop);
    EXPECT_EQ(result.Value().effective.displacement256, 0U);
    probes[0].outcome = ProbeOutcome::Failed;
    result = ResolveVisualSpec(kSpec, kPolicy, kTarget, probes);
    ASSERT_TRUE(result.Ok());
    EXPECT_EQ(result.Value().assessment.failed, 1U);
    EXPECT_EQ(result.Value().effective.material, VisualMaterial::Solid);
    EXPECT_EQ(result.Value().effective.tintArgb, 0xFF112233U);
    EXPECT_EQ(result.Value().effective.durationUs, 0U);
    auto target = kTarget;
    ++target.build;
    result = ResolveVisualSpec(kSpec, kPolicy, target, kVerified);
    ASSERT_TRUE(result.Ok());
    EXPECT_EQ(result.Value().assessment.unprobed, 3U);
    EXPECT_EQ(result.Value().effective.material, VisualMaterial::Solid);
    target = kTarget;
    ++target.adapterVersion;
    result = ResolveVisualSpec(kSpec, kPolicy, target, kVerified);
    ASSERT_TRUE(result.Ok());
    EXPECT_EQ(result.Value().assessment.unprobed, 3U);
    probes = kVerified;
    probes[0].evidence = 0;
    EXPECT_EQ(ResolveVisualSpec(kSpec, kPolicy, kTarget, probes).Error(), E_INVALIDARG);
}

TEST(VisualSpecTest, AccessibilityOverridesAndSourceWithdrawal)
{
    auto policy = kPolicy;
    policy.sourceAvailable = false;
    auto result = ResolveVisualSpec(kSpec, policy, kTarget, kVerified);
    ASSERT_TRUE(result.Ok());
    EXPECT_EQ(result.Value().effective.material, VisualMaterial::Backdrop);
    policy.sourceAvailable = true;
    policy.reduceMotion = true;
    result = ResolveVisualSpec(kSpec, policy, kTarget, kVerified);
    ASSERT_TRUE(result.Ok());
    EXPECT_EQ(result.Value().effective.durationUs, 0U);
    EXPECT_EQ(result.Value().effective.material, VisualMaterial::Backdrop);
    policy.reduceMotion = false;
    policy.highContrast = true;
    policy.systemBackground = 0xFFFEFDFCU;
    result = ResolveVisualSpec(kSpec, policy, kTarget, kVerified);
    ASSERT_TRUE(result.Ok());
    EXPECT_EQ(result.Value().effective.material, VisualMaterial::Solid);
    EXPECT_EQ(result.Value().effective.tintArgb, policy.systemBackground);
    EXPECT_EQ(result.Value().effective.durationUs, 0U);
    policy.highContrast = false;
    result = ResolveVisualSpec(kSpec, policy, kTarget, kVerified);
    ASSERT_TRUE(result.Ok());
    EXPECT_EQ(result.Value().effective, kSpec);
    policy.backdropBit = policy.displacementBit;
    EXPECT_EQ(ResolveVisualSpec(kSpec, policy, kTarget, kVerified).Error(), E_INVALIDARG);
}
} // namespace
