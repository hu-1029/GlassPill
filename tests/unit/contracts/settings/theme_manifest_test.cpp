#include <gp/contracts/settings/theme_manifest.h>

#include <gtest/gtest.h>

#include <array>

namespace
{
using namespace gp::contracts::settings;
ThemeManifest Sample()
{
    ThemeManifest result;
    result.author = "作者";
    result.license = "MIT";
    auto& p = result.entries.emplace_back().profile;
    p.module = 1;
    p.revision = 11;
    p.optionalFields[1] = {5};
    p.optionalFields[99] = {'r', 'u', 'n', 0, 255};
    return result;
}

ThemeModule Taskbar()
{
    ThemeModule module;
    module.target = {1, 22621, 1, 64, 2, 1, 0};
    module.available = true;
    module.selected = true;
    module.known = 3;
    module.fields[1] = {0, {{5}, {7}}};
    return module;
}

TEST(ThemeManifestTest, SingleRecordMigrationPreservesUnknownBytesAndReadOnlySnapshot)
{
    auto p = Sample().entries.front().profile;
    const auto bytes = SerializeProfile(p).Value();
    auto migrated = DeserializeTheme(bytes).Value();
    EXPECT_TRUE(migrated.standalone);
    EXPECT_EQ(SerializeTheme(migrated).Value(), bytes);
    migrated.standalone = false;
    migrated.author = "作者";
    migrated.license = "MIT";
    const auto wire = SerializeTheme(migrated).Value();
    EXPECT_EQ(DeserializeTheme(wire).Value(), Sample());
    EXPECT_EQ(SerializeTheme(DeserializeTheme(wire).Value()).Value(), wire);
    const ThemeModule modules[]{Taskbar()};
    auto preview = PreviewTheme(wire, modules, {});
    ASSERT_TRUE(preview);
    EXPECT_EQ(preview.Value().differences[0].ignoredFields, std::vector<uint32_t>{99});
    EXPECT_EQ(preview.Value().differences[0].selectedFields, std::vector<uint32_t>{1});
    p.module = 0;
    const auto old = SerializeProfile(p).Value();
    preview = PreviewTheme(old, modules, {});
    ASSERT_TRUE(preview);
    EXPECT_TRUE(preview.Value().differences.front().readOnly);
    EXPECT_TRUE(preview.Value().differences.front().selectedFields.empty());
    EXPECT_EQ(SerializeTheme(preview.Value().manifest).Value(), old);
}

TEST(ThemeManifestTest, ReportEachLocalDifferenceAndSkipUnavailableEntries)
{
    auto m = Sample();
    auto& entry = m.entries[0];
    entry.font = "Absent";
    entry.profile.resources = {{1}, {2}, {3}};
    m.entries.push_back(m.entries.front());
    m.entries.back().profile.display = 17;
    m.entries.push_back(m.entries.front());
    m.entries.back().profile.module = 2;
    ThemeModule modules[]{Taskbar(), Taskbar()};
    modules[0].fonts = {"Local"};
    modules[0].images = {{3}};
    modules[1].target.module = 2;
    modules[1].available = false;
    auto result = PreviewTheme(SerializeTheme(m).Value(), modules, {});
    ASSERT_TRUE(result);
    const auto& diffs = result.Value().differences;
    ASSERT_EQ(diffs.size(), 3U);
    EXPECT_TRUE(diffs[0].missingFont);
    EXPECT_EQ(diffs[0].substituteFont, "Local");
    EXPECT_EQ(diffs[0].missingImages, (std::vector<ProfileResource>{{1}, {2}}));
    EXPECT_EQ(diffs[0].substituteImages, modules[0].images);
    EXPECT_TRUE(diffs[1].missingDisplay);
    EXPECT_EQ(diffs[1].displays, std::vector<uint64_t>{0});
    EXPECT_TRUE(diffs[2].missingService);
    for (const auto& diff : diffs)
        EXPECT_TRUE(diff.selectedFields.empty());
}

TEST(ThemeManifestTest, ServiceSubstitutionRequiresCurrentLocalEvidenceAndNeverSelectsFields)
{
    auto m = Sample();
    m.entries.front().profile.module = 2;
    const auto wire = SerializeTheme(m).Value();
    ThemeModule modules[]{Taskbar(), Taskbar()};
    modules[1].target.module = 2;
    modules[1].available = false;
    modules[0].alternativesFor[2] = 1;
    CapabilityProbe probes[]{{modules[0].target, 1, ProbeOutcome::Verified, 73, 0}};
    const auto preview = PreviewTheme(wire, modules, probes);
    ASSERT_TRUE(preview);
    const auto& diff = preview.Value().differences.front();
    EXPECT_TRUE(diff.missingService);
    EXPECT_TRUE(diff.selectedFields.empty());
    EXPECT_EQ(diff.substituteServices, std::vector<ProfileTarget>{modules[0].target});
    ++probes[0].target.adapterVersion;
    EXPECT_TRUE(PreviewTheme(wire, modules, probes).Value().differences.front().substituteServices.empty());
}

TEST(ThemeManifestTest, OnlyCurrentVerifiedStaticAlternativeMayBePreviewed)
{
    auto m = Sample();
    auto& p = m.entries[0].profile;
    p.capabilities = {2, 8};
    ThemeModule modules[]{Taskbar()};
    CapabilityProbe probes[]{{modules[0].target, 2, ProbeOutcome::Unsupported, 0, 1},
                             {modules[0].target, 1, ProbeOutcome::Verified, 73, 0}};
    const auto wire = SerializeTheme(m).Value();
    auto diff = PreviewTheme(wire, modules, probes).Value().differences.front();
    EXPECT_EQ(diff.assessment.unknown, 8U);
    EXPECT_EQ(diff.assessment.unsupported, 2U);
    EXPECT_EQ(diff.substitutes, 1U);
    EXPECT_TRUE(diff.selectedFields.empty());
    ++probes[1].target.buildRevision;
    EXPECT_EQ(PreviewTheme(wire, modules, probes).Value().differences.front().substitutes, 0U);
    probes[0].outcome = ProbeOutcome::Failed;
    EXPECT_EQ(PreviewTheme(wire, modules, probes).Value().differences.front().assessment.failed, 2U);
    p.capabilities = {};
    modules[0].fields[1].capability = 2;
    EXPECT_TRUE(
        PreviewTheme(SerializeTheme(m).Value(), modules, probes).Value().differences.front().selectedFields.empty());
}

TEST(ThemeManifestTest, UnknownModuleIsInertOnlyWhenOptionalAndFieldsAreWhitelisted)
{
    auto m = Sample();
    EXPECT_EQ(PreviewTheme(SerializeTheme(m).Value(), {}, {}).Error(), HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
    m.entries[0].required = false;
    EXPECT_TRUE(PreviewTheme(SerializeTheme(m).Value(), {}, {}).Value().differences[0].missingService);
    const ThemeModule modules[]{Taskbar()};
    m.entries[0].profile.optionalFields[1] = {'c', 'm', 'd'};
    EXPECT_EQ(PreviewTheme(SerializeTheme(m).Value(), modules, {}).Error(), kInvalidProfile);
    m.entries[0].profile.resources = {{1}, {1}};
    EXPECT_EQ(SerializeTheme(m).Error(), kInvalidProfile);
    m.entries[0].profile.resources.clear();
    m.assets.emplace_back();
    EXPECT_EQ(SerializeTheme(m).Error(), kInvalidProfile);
}
} // namespace
