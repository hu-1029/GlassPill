#include <gp/base/core/strings.h>
#include <gp/contracts/ipc/profile_protocol.h>
#include <gp/services/profile/change_journal.h>
#include <gp/services/themes/local_package.h>

#include <gtest/gtest.h>
#include <wil/resource.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <objbase.h>

namespace
{
namespace fs = std::filesystem;
using namespace gp::contracts::settings;
using namespace gp::services::profile;
using gp::services::themes::PreviewLocalPackage;
using Bytes = gp::base::config::PackageBytes;
constexpr FieldKey kTaskbar{1, 0, 7};
constexpr FieldKey kOther{2, 0, 7};
constexpr HRESULT kConflict = gp::contracts::ipc::kProfileConflict;

ThemeManifest Preset()
{
    ThemeManifest m;
    m.author = "Local";
    m.license = "CC0";
    auto& p = m.entries.emplace_back().profile;
    p.module = kTaskbar.module;
    p.capabilities.required = 1;
    p.optionalFields[7] = {9};
    p.optionalFields[88] = {'a', '.', 'l', 'n', 'k'};
    Bytes rgba{'R', 'G', 'B', 'A', 1, 0, 0, 0, 1, 0, 0, 0, 1, 2, 3, 4};
    const auto digest = gp::base::config::ImageDigest(rgba).Value();
    p.resources.push_back(digest);
    m.assets.push_back({"icons/a.rgba", digest, rgba});
    return m;
}

class LocalPackageTest : public testing::Test
{
  protected:
    void SetUp() override
    {
        GUID guid{};
        ASSERT_EQ(::CoCreateGuid(&guid), S_OK);
        token = gp::base::core::FormatGuid(guid);
        ASSERT_EQ(token.size(), 38U);
        dir = fs::temp_directory_path() / token;
        ASSERT_TRUE(fs::create_directory(dir));
        for (uint32_t i = 0; i < modules.size(); ++i)
        {
            auto& module = modules[i];
            module.target = {i + 1, 22621, 1, 64, 2, 1, 0};
            module.available = true;
            module.selected = i == 0;
            module.known = 1;
            module.fields[7] = {1, {{9}}};
            probes[i] = {module.target, 1, ProbeOutcome::Verified, 44, 0};
        }
    }

    void TearDown() override
    {
        journal.reset();
        if (token.size() == 38 && dir.filename() == token)
            fs::remove_all(dir);
    }

    void OpenJournal()
    {
        auto log = ChangeJournal::File::Open((dir / L"journal").native());
        auto data = ChangeJournal::File::Open((dir / L"fields").native());
        ASSERT_TRUE(log);
        ASSERT_TRUE(data);
        journal = std::make_unique<ChangeJournal>(std::move(log).Value(), std::move(data).Value());
    }

    void WriteFixture(const Bytes& bytes)
    {
        std::ofstream out(dir / L"input", std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        ASSERT_TRUE(out.good());
    }

    wil::unique_hfile Input()
    {
        return wil::unique_hfile(::CreateFileW((dir / L"input").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    }

    std::wstring token;
    fs::path dir;
    std::array<ThemeModule, 2> modules{};
    std::array<CapabilityProbe, 2> probes{};
    std::unique_ptr<ChangeJournal> journal;
};

TEST_F(LocalPackageTest, OfflineTaskbarOnlyLeavesInputAndCallerPositionIntact)
{
    const auto preset = Preset();
    const auto bytes = SerializeTheme(preset).Value();
    ASSERT_NO_FATAL_FAILURE(WriteFixture(bytes));
    auto file = Input();
    ASSERT_TRUE(file);
    ASSERT_EQ(::SetFilePointer(file.get(), 3, nullptr, FILE_BEGIN), 3U);
    const auto preview = PreviewLocalPackage(file.get(), std::span(modules).first(1), std::span(probes).first(1));
    ASSERT_TRUE(preview) << std::hex << preview.Error();
    EXPECT_EQ(preview.Value().manifest, preset);
    EXPECT_EQ(preview.Value().differences[0].selectedFields, std::vector<uint32_t>{7});
    EXPECT_EQ(::SetFilePointer(file.get(), 0, nullptr, FILE_CURRENT), 3U);
    EXPECT_EQ(std::distance(fs::directory_iterator(dir), fs::directory_iterator{}), 1);
    EXPECT_EQ(PreviewLocalPackage(INVALID_HANDLE_VALUE, {}, {}).Error(), E_INVALIDARG);
}

TEST_F(LocalPackageTest, RejectedWireSamplesLeaveNoWrites)
{
    auto reject = [&](const Bytes& bytes, HRESULT expected) {
        ASSERT_NO_FATAL_FAILURE(WriteFixture(bytes));
        auto file = Input();
        ASSERT_TRUE(file);
        const auto before = fs::last_write_time(dir / L"input");
        EXPECT_EQ(PreviewLocalPackage(file.get(), modules, probes).Error(), expected);
        EXPECT_EQ(fs::last_write_time(dir / L"input"), before);
        EXPECT_EQ(std::distance(fs::directory_iterator(dir), fs::directory_iterator{}), 1);
        EXPECT_EQ(fs::file_size(dir / L"input"), bytes.size());
    };
    auto m = Preset();
    const auto valid = SerializeTheme(m).Value();
    auto path = valid;
    const std::string name = "icons/a.rgba";
    const auto start = std::search(path.begin(), path.end(), name.begin(), name.end());
    ASSERT_NE(start, path.end());
    std::fill_n(start, 5, static_cast<uint8_t>('.'));
    reject(path, kInvalidProfile);
    auto duplicate = gp::base::config::DecodePackage(valid).Value();
    duplicate.records.push_back(duplicate.records.front());
    reject(gp::base::config::EncodePackage(duplicate).Value(), kInvalidProfile);
    auto excessive = valid;
    std::fill_n(excessive.end() - 20, 4, static_cast<uint8_t>(255));
    reject(excessive, gp::base::config::kPackageTooLarge);
    m.entries[0].profile.module = 77;
    reject(SerializeTheme(m).Value(), HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
    reject(Bytes(gp::base::config::kPackageLimit + 1U), gp::base::config::kPackageTooLarge);
}

TEST_F(LocalPackageTest, PreviewSelectionAndRealJournalReadback)
{
    auto m = Preset();
    m.entries.push_back(m.entries.front());
    m.entries.back().profile.module = kOther.module;
    const auto bytes = SerializeTheme(m).Value();
    ASSERT_NO_FATAL_FAILURE(WriteFixture(bytes));
    ASSERT_NO_FATAL_FAILURE(OpenJournal());
    ASSERT_EQ(journal->WriteUserField(kOther, Bytes{42}), S_OK);
    auto file = Input();
    const auto preview = PreviewLocalPackage(file.get(), modules, probes);
    ASSERT_TRUE(preview);
    EXPECT_TRUE(preview.Value().differences[1].selectedFields.empty());
    EXPECT_EQ(journal->Inspect().Value().lastId, 0U);
    const auto& p = preview.Value().manifest.entries[0].profile;
    const ModuleChange plan[]{{p, modules[0].target, modules[0].known, preview.Value().differences[0].selectedFields}};
    ASSERT_EQ(journal->Execute(1, plan, probes), S_OK);
    EXPECT_EQ(journal->ReadField(kTaskbar).Value(), (FieldValue{true, p.optionalFields.at(7), 1}));
    EXPECT_EQ(journal->ReadField(kOther).Value(), (FieldValue{true, {42}, 0}));
    EXPECT_FALSE(journal->ReadField({1, 0, 88}).Value().present);
    EXPECT_EQ(journal->Execute(1, plan, probes), kConflict);
    ASSERT_EQ(journal->Rollback(1, 1), S_OK);
    EXPECT_FALSE(journal->ReadField(kTaskbar).Value().present);
    EXPECT_EQ(journal->ReadField(kOther).Value(), (FieldValue{true, {42}, 0}));
    EXPECT_EQ(journal->Rollback(1, 1), kConflict);
}

TEST_F(LocalPackageTest, LostEvidenceAtCommitRecoveryReplayAndConditionalUndo)
{
    ASSERT_NO_FATAL_FAILURE(OpenJournal());
    ASSERT_EQ(journal->WriteUserField(kTaskbar, Bytes{3}), S_OK);
    ASSERT_EQ(journal->WriteUserField(kOther, Bytes{4}), S_OK);
    auto m = Preset();
    m.entries.push_back(m.entries.front());
    m.entries.back().profile.module = kOther.module;
    modules[1].selected = true;
    const auto preview = PreviewTheme(SerializeTheme(m).Value(), modules, probes);
    ASSERT_TRUE(preview);
    std::vector<ModuleChange> changes;
    for (size_t i = 0; i < modules.size(); ++i)
        changes.push_back({preview.Value().manifest.entries[i].profile, modules[i].target, modules[i].known,
                           preview.Value().differences[i].selectedFields});
    auto stale = probes;
    ++stale[1].target.buildRevision;
    EXPECT_EQ(journal->Preflight(1, changes, stale), HRESULT_FROM_WIN32(ERROR_RETRY));
    EXPECT_EQ(journal->Inspect().Value().lastId, 0U);
    for (uint64_t id : {1U, 2U})
    {
        ASSERT_EQ(journal->Begin(id, changes, probes), S_OK);
        for (size_t i = 0; i < changes.size(); ++i)
        {
            const auto receipt = journal->ApplyNext(id);
            ASSERT_TRUE(receipt);
            ASSERT_EQ(journal->Acknowledge(receipt.Value()), S_OK);
        }
        EXPECT_EQ(journal->Commit(id, changes, stale), HRESULT_FROM_WIN32(ERROR_RETRY));
        journal.reset();
        ASSERT_NO_FATAL_FAILURE(OpenJournal());
        ASSERT_EQ(journal->Recover(), S_OK);
        EXPECT_EQ(journal->Recover(), S_FALSE);
        EXPECT_EQ(journal->ReadField(kTaskbar).Value(), (FieldValue{true, {3}, 0}));
        EXPECT_EQ(journal->ReadField(kOther).Value(), (FieldValue{true, {4}, 0}));
    }
    ASSERT_EQ(journal->Execute(3, changes, probes), S_OK);
    const auto snapshot = journal->Inspect().Value();
    ASSERT_EQ(snapshot.committed.size(), 2U);
    EXPECT_EQ(snapshot.committed[0].original.bytes, Bytes{3});
    EXPECT_EQ(snapshot.committed[1].target.owner, 3U);
    ASSERT_EQ(journal->WriteUserField(kOther, Bytes{55}), S_OK);
    EXPECT_EQ(journal->Rollback(3, 1), kConflict);
    EXPECT_EQ(journal->ReadField(kTaskbar).Value(), (FieldValue{true, {3}, 0}));
    EXPECT_EQ(journal->ReadField(kOther).Value(), (FieldValue{true, {55}, 0}));
    EXPECT_EQ(journal->Inspect().Value().conflicts, std::vector<FieldKey>{kOther});
}
} // namespace
