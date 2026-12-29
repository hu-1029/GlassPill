#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/contracts/ipc/profile_protocol.h>
#include <gp/contracts/settings/profile_capabilities.h>
#include <gp/contracts/settings/profile_v2.h>
#include <gp/contracts/settings/taskbar_transparency.h>

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <objbase.h>
#include <string>
#include <utility>
#include <vector>

namespace
{
using namespace gp::contracts::settings;
namespace bar = gp::contracts::settings::taskbar_transparency;
using Bytes = std::vector<uint8_t>;

static_assert(kSchemaVersion == 1 && kProfileSchema == 2);
static_assert(bar::kShape.key == L"Shape" && bar::kDesktopEffect.key == L"Desktop.Effect");
static_assert(static_cast<uint32_t>(TaskbarShape::SegmentedCapsule) == 2 &&
              static_cast<uint32_t>(TaskbarEffect::Blur) == 4);

// 独立的小端样本，避免编码和解码同时改错却仍能相互读回。
const Bytes kSample = {2, 0, 0, 0, 59, 0, 0, 0, 9, 0, 0, 0, 1, 0, 0, 0, 7, 0,   0,  0, 0, 0, 0, 0, 3, 0, 0, 0,   0, 0,
                       0, 0, 1, 0, 0,  0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 128, 42, 0, 0, 0, 3, 0, 0, 0, 0, 255, 1};

TEST(ProfileTest, IndependentWireSampleAndOpaqueExtensionsRoundTrip)
{
    auto read = DeserializeProfile(kSample);
    ASSERT_TRUE(read.Ok());
    auto& profile = read.Value();
    EXPECT_EQ(profile.revision, 0x100000009ULL);
    EXPECT_EQ(profile.module, 7U);
    EXPECT_EQ(profile.display, 3U);
    EXPECT_EQ(profile.capabilities.required, 1U);
    EXPECT_EQ(profile.capabilities.optional, 0x8000000000000002ULL);
    EXPECT_EQ(profile.optionalFields.at(42), (Bytes{0, 255, 1}));
    const auto encoded = SerializeProfile(profile);
    ASSERT_TRUE(encoded.Ok());
    EXPECT_EQ(encoded.Value(), kSample);

    profile.resources.push_back(ProfileResource{1, 2, 3});
    profile.resources.push_back(ProfileResource{4, 5, 6});
    profile.optionalFields[99] = {};
    const auto extended = SerializeProfile(profile);
    ASSERT_TRUE(extended.Ok());
    const auto again = DeserializeProfile(extended.Value());
    ASSERT_TRUE(again.Ok());
    EXPECT_EQ(again.Value(), profile);
}

TEST(ProfileTest, FutureAndDamagedRecordsTwiceLeaveCurrentBytesUntouched)
{
    const Bytes current = kSample;
    for (const auto offset : {0U, 4U, 20U, 40U, 48U, 52U})
    {
        Bytes input = kSample;
        input[offset] = static_cast<uint8_t>(offset == 48 ? 0 : 255);
        const auto before = input;
        for (int pass = 0; pass < 2; ++pass)
        {
            const auto result = DeserializeProfile(input);
            EXPECT_EQ(result.Error(), offset == 0 ? kProfileVersionMismatch : kInvalidProfile);
            EXPECT_EQ(input, before);
        }
    }
    for (size_t size = 0; size < current.size(); ++size)
        EXPECT_TRUE(DeserializeProfile(std::span<const uint8_t>(current).first(size)).Failed());

    auto duplicate = kSample;
    duplicate.insert(duplicate.end(), kSample.begin() + 48, kSample.end());
    duplicate[4] = static_cast<uint8_t>(duplicate.size());
    EXPECT_EQ(DeserializeProfile(duplicate).Error(), kInvalidProfile);
    const auto restored = DeserializeProfile(current);
    ASSERT_TRUE(restored.Ok());
    const auto replay = SerializeProfile(restored.Value());
    ASSERT_TRUE(replay.Ok());
    EXPECT_EQ(replay.Value(), kSample);
}

TEST(ProfileTest, ExactSizeLimitAndOverrun)
{
    ProfileV2 profile;
    profile.module = 1;
    profile.optionalFields[1].resize(kMaxProfileBytes - 56U);
    const auto full = SerializeProfile(profile);
    ASSERT_TRUE(full.Ok());
    EXPECT_EQ(full.Value().size(), kMaxProfileBytes);
    EXPECT_TRUE(DeserializeProfile(full.Value()).Ok());
    profile.optionalFields[1].push_back(1);
    EXPECT_EQ(SerializeProfile(profile).Error(), kInvalidProfile);
    profile.schema = 3;
    EXPECT_EQ(SerializeProfile(profile).Error(), kProfileVersionMismatch);
}

constexpr ProfileTarget kTarget{7, 22621, 1, 64, 2, 1, 3};
constexpr auto kVerified = ProbeOutcome::Verified;
constexpr CapabilityProbe kProof{kTarget, 1, kVerified, 81, 0};

// 只在测试目标组装两份契约。生产代码的 settings 与 ipc 不互相引用。
TEST(ProfileTest, CommitEnvelopeAndSnapshotMustBothMatchCurrentRevision)
{
    namespace ipc = gp::contracts::ipc;
    static_assert(kMaxProfileBytes == ipc::kMaxProfilePayload);
    constexpr uint64_t current = 0x100000009ULL;
    const std::array probes{kProof};
    ipc::ProfileMessage request{99, 1, 7, ipc::ProfileOperation::Commit, 42, current, 123};
    const auto check = [&](const Bytes& payload) -> HRESULT {
        const auto hr = ipc::ValidateProfileRequest(request, sizeof(request) + payload.size(), 7, current);
        if (FAILED(hr))
            return hr;
        const auto read = DeserializeProfile(payload);
        if (read.Failed())
            return read.Error();
        return CheckProfileCommit(read.Value(), kProfileSchema, current, kTarget, 1, probes);
    };
    EXPECT_EQ(check(kSample), S_OK);
    auto candidate = kSample;
    --candidate[8];
    EXPECT_EQ(check(candidate), ipc::kProfileConflict);
    candidate = kSample;
    candidate[32] = 4;
    EXPECT_EQ(check(candidate), HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
    --request.revision;
    EXPECT_EQ(check(kSample), ipc::kProfileConflict);
}

TEST(ProfileTest, OnlyFreshEvidenceCanSatisfyRequiredBits)
{
    ProfileV2 profile;
    profile.module = kTarget.module;
    profile.display = kTarget.display;
    profile.revision = 7;
    profile.capabilities = {1, 30};
    std::array probes{kProof, CapabilityProbe{kTarget, 2, ProbeOutcome::Unsupported, 82, 1},
                      CapabilityProbe{kTarget, 4, ProbeOutcome::Failed, 83, 0},
                      CapabilityProbe{kTarget, 16, kVerified, 84, 0}};
    constexpr uint64_t known = 15;
    const auto preview = AssessProfile(profile, kTarget, known, probes);
    ASSERT_TRUE(preview.Ok());
    EXPECT_EQ(preview.Value().verified, 1U);
    EXPECT_EQ(preview.Value().unsupported, 2U);
    EXPECT_EQ(preview.Value().failed, 4U);
    EXPECT_EQ(preview.Value().unprobed, 8U);
    EXPECT_EQ(preview.Value().unknown, 16U);
    EXPECT_EQ(preview.Value().missingOptional, 30U);
    EXPECT_EQ(CheckProfileCommit(profile, 2, 7, kTarget, known, probes), S_OK);
    for (const uint64_t bit : {2ULL, 4ULL, 8ULL, 16ULL})
    {
        profile.capabilities = {bit, 0};
        const auto expected = (bit == 2 || bit == 16) ? ERROR_NOT_SUPPORTED : ERROR_RETRY;
        EXPECT_EQ(CheckProfileCommit(profile, 2, 7, kTarget, known, probes), HRESULT_FROM_WIN32(expected));
    }
    profile.capabilities = {1, 0};
    probes[0].evidence = 0;
    EXPECT_EQ(CheckProfileCommit(profile, 2, 7, kTarget, known, probes), E_INVALIDARG);
    probes[0] = kProof;
    probes[1] = kProof;
    EXPECT_EQ(CheckProfileCommit(profile, 2, 7, kTarget, known, probes), E_INVALIDARG);
}

TEST(ProfileTest, ChangingScopeOrRevisionRevokesPreviewAndRetryNeedsNewProof)
{
    auto read = DeserializeProfile(kSample);
    ASSERT_TRUE(read.Ok());
    const auto& profile = read.Value();
    std::array probes{kProof};
    const auto commit = [&] { return CheckProfileCommit(profile, 2, profile.revision, kTarget, 1, probes); };
    EXPECT_EQ(commit(), S_OK);
    for (auto field : {&ProfileTarget::module, &ProfileTarget::build, &ProfileTarget::buildRevision,
                       &ProfileTarget::architecture, &ProfileTarget::view, &ProfileTarget::adapterVersion})
    {
        probes[0] = kProof;
        ++(probes[0].target.*field);
        EXPECT_EQ(commit(), HRESULT_FROM_WIN32(ERROR_RETRY));
    }
    probes[0] = kProof;
    ++probes[0].target.display;
    EXPECT_EQ(commit(), HRESULT_FROM_WIN32(ERROR_RETRY));
    probes[0] = kProof;
    probes[0].outcome = ProbeOutcome::Failed;
    EXPECT_EQ(commit(), HRESULT_FROM_WIN32(ERROR_RETRY));
    EXPECT_EQ(commit(), HRESULT_FROM_WIN32(ERROR_RETRY));
    probes[0] = kProof;
    EXPECT_EQ(commit(), S_OK);
    EXPECT_EQ(CheckProfileCommit(profile, 3, profile.revision, kTarget, 1, probes), kProfileVersionMismatch);
    EXPECT_EQ(CheckProfileCommit(profile, 2, profile.revision + 1, kTarget, 1, probes),
              HRESULT_FROM_WIN32(ERROR_TRANSACTIONAL_CONFLICT));
}

constexpr LegacyProfileKey kKeys[] = {{1, bar::kSection, bar::kShape.key},
                                      {2, bar::kSection, bar::kDesktopEffect.key},
                                      {3, bar::kSection, bar::kEnabled.key},
                                      {4, bar::kSection, L"UnknownOptional"}};

// 直接核对注册表类型及值字节（包括字符串终止符），避免用同一解码器做预期和实测。
auto RawValue(const std::wstring& path, const wchar_t* key)
{
    DWORD type = 0;
    Bytes bytes(128);
    DWORD length = static_cast<DWORD>(bytes.size());
    const auto status =
        RegGetValueW(HKEY_CURRENT_USER, path.c_str(), key, RRF_RT_ANY | RRF_NOEXPAND, &type, bytes.data(), &length);
    EXPECT_EQ(status, ERROR_SUCCESS);
    bytes.resize(length);
    return std::make_pair(type, bytes);
}

TEST(ProfileTest, OriginalAndSlimRegistrySnapshotsReadTwiceNeverActivateOrRewriteKeys)
{
    for (const bool original : {true, false})
    {
        SCOPED_TRACE(original);
        GUID id{};
        ASSERT_EQ(CoCreateGuid(&id), S_OK);
        const auto name = gp::base::core::FormatGuid(id);
        ASSERT_FALSE(name.empty());
        const auto root = L"Software\\GlassPill.Test\\" + name;
        const auto section = root + L"\\" + std::wstring(bar::kSection);
        auto cleanup =
            gp::base::core::MakeScopeExit([&]() noexcept { (void)RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str()); });
        const auto backend = gp::base::config::CreateRegistryBackend(HKEY_CURRENT_USER, root);
        ASSERT_NE(backend, nullptr);
        ASSERT_EQ(backend->Write(L"", kSchemaVersionKey, 1U), S_OK);
        ASSERT_EQ(backend->Write(L"", L"Revision", 17U), S_OK);
        if (original)
        {
            ASSERT_EQ(backend->Write(bar::kSection, bar::kShape.key, 2U), S_OK);
        }
        ASSERT_EQ(backend->Write(bar::kSection, bar::kDesktopEffect.key, original ? 4U : 1U), S_OK);
        ASSERT_EQ(backend->Write(bar::kSection, bar::kEnabled.key, 1U), S_OK);
        ASSERT_EQ(backend->Write(bar::kSection, L"UnknownOptional", std::wstring(L"保留")), S_OK);
        const auto raw = [&] {
            std::vector values{RawValue(root, L"SchemaVersion"), RawValue(root, L"Revision"),
                               RawValue(section, L"Desktop.Effect"), RawValue(section, L"Enabled"),
                               RawValue(section, L"UnknownOptional")};
            if (original)
                values.push_back(RawValue(section, L"Shape"));
            return values;
        };
        const auto before = raw();
        Bytes first;
        for (int pass = 0; pass < 2; ++pass)
        {
            const auto read = ReadLegacyProfile(*backend, kKeys);
            ASSERT_TRUE(read.Ok());
            const auto& snapshot = read.Value();
            EXPECT_EQ(snapshot.revision, 17U);
            EXPECT_EQ(snapshot.module, 0U);
            EXPECT_EQ(snapshot.capabilities, ProfileCapabilities{});
            EXPECT_EQ(snapshot.optionalFields.contains(1), original);
            EXPECT_EQ(snapshot.optionalFields.at(2),
                      (Bytes{4, 0, 0, 0, static_cast<uint8_t>(original ? 4 : 1), 0, 0, 0}));
            EXPECT_EQ(snapshot.optionalFields.at(4), (Bytes{1, 0, 0, 0, 0xDD, 0x4F, 0x59, 0x75}));
            EXPECT_EQ(CheckProfileCommit(snapshot, 2, 17, kTarget, 0, {}), E_ACCESSDENIED);
            const auto bytes = SerializeProfile(snapshot);
            ASSERT_TRUE(bytes.Ok());
            if (pass == 0)
                first = bytes.Value();
            EXPECT_EQ(bytes.Value(), first);
            const auto back = DeserializeProfile(first);
            ASSERT_TRUE(back.Ok());
            EXPECT_EQ(back.Value(), snapshot);
            EXPECT_EQ(raw(), before);
            if (!original)
            {
                EXPECT_EQ(backend->Read(bar::kSection, bar::kShape.key).Error(),
                          HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
            }
        }
        ASSERT_EQ(RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str()), ERROR_SUCCESS);
        cleanup.Dismiss();
    }
}

TEST(ProfileTest, InvalidRootTypesAndFutureSchemaNeverFallBackToLegacy)
{
    const auto backend = gp::base::config::CreateMemoryBackend();
    ASSERT_NE(backend, nullptr);
    ASSERT_EQ(backend->Write(L"", kSchemaVersionKey, 3U), S_OK);
    for (int pass = 0; pass < 2; ++pass)
        EXPECT_EQ(ReadLegacyProfile(*backend, kKeys).Error(), kProfileVersionMismatch);
    ASSERT_EQ(backend->Write(L"", kSchemaVersionKey, std::wstring(L"1")), S_OK);
    for (int pass = 0; pass < 2; ++pass)
        EXPECT_EQ(ReadLegacyProfile(*backend, kKeys).Error(), kInvalidProfile);
    ASSERT_EQ(backend->Write(L"", kSchemaVersionKey, 1U), S_OK);
    const auto noRevision = ReadLegacyProfile(*backend, kKeys);
    ASSERT_TRUE(noRevision.Ok());
    EXPECT_EQ(noRevision.Value().revision, 0U);
    const LegacyProfileKey duplicate[] = {kKeys[0], kKeys[0]};
    EXPECT_EQ(ReadLegacyProfile(*backend, duplicate).Error(), E_INVALIDARG);
    ASSERT_EQ(backend->Write(L"", L"Revision", std::wstring(L"broken")), S_OK);
    EXPECT_EQ(ReadLegacyProfile(*backend, kKeys).Error(), kInvalidProfile);
}

TEST(ProfileTest, MemoryBackendCapturesSameDwordBytesAsRegistry)
{
    const auto backend = gp::base::config::CreateMemoryBackend();
    ASSERT_NE(backend, nullptr);
    ASSERT_EQ(backend->Write(L"", kSchemaVersionKey, 1U), S_OK);
    ASSERT_EQ(backend->Write(bar::kSection, bar::kEnabled.key, true), S_OK);
    ASSERT_EQ(backend->Write(bar::kSection, L"UnknownOptional", int32_t{-1}), S_OK);
    const auto read = ReadLegacyProfile(*backend, kKeys);
    ASSERT_TRUE(read.Ok());
    EXPECT_EQ(read.Value().optionalFields.at(3), (Bytes{4, 0, 0, 0, 1, 0, 0, 0}));
    EXPECT_EQ(read.Value().optionalFields.at(4), (Bytes{4, 0, 0, 0, 255, 255, 255, 255}));
}
} // namespace
