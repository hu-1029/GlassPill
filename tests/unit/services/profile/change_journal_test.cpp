#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/contracts/ipc/profile_protocol.h>
#include <gp/services/profile/change_journal.h>

#include <gtest/gtest.h>
#include <wil/resource.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <objbase.h>
#include <thread>

namespace
{
namespace fs = std::filesystem;
using namespace gp::services::profile;
using namespace gp::contracts::settings;
using File = ChangeJournal::File;
constexpr FieldKey kFirst{1, 0, 7};
constexpr FieldKey kSecond{2, 13, 7};
constexpr HRESULT kConflict = gp::contracts::ipc::kProfileConflict;
constexpr HRESULT kFull = HRESULT_FROM_WIN32(ERROR_DISK_FULL);
using Bytes = std::vector<uint8_t>;

struct Batch
{
    std::array<ModuleChange, 2> modules{};
    std::array<CapabilityProbe, 2> probes{};
    explicit Batch(uint64_t revision = 0, uint8_t value = 9)
    {
        size_t i = 0;
        for (const auto key : {kFirst, kSecond})
        {
            auto& change = modules[i];
            auto& p = change.profile;
            p.revision = revision;
            p.module = key.module;
            p.display = key.display;
            p.capabilities.required = 1;
            p.optionalFields[7] = {value};
            p.optionalFields[99] = {0, 255};
            change.target = {key.module, 22621, 1, 64, 2, 1, key.display};
            change.known = 1;
            change.fields = {7};
            probes[i++] = {change.target, 1, ProbeOutcome::Verified, 77, 0};
        }
    }
};

void ApplyBoth(ChangeJournal& journal, uint64_t id)
{
    for (uint32_t step : {1U, 2U})
    {
        auto receipt = journal.ApplyNext(id);
        ASSERT_TRUE(receipt.Ok());
        ASSERT_EQ(receipt.Value().step, step);
        ASSERT_EQ(journal.Acknowledge(receipt.Value()), S_OK);
    }
}

void Publish(ChangeJournal& journal, uint64_t id, const Batch& batch)
{
    ASSERT_EQ(journal.Begin(id, batch.modules, batch.probes), S_OK);
    ASSERT_NO_FATAL_FAILURE(ApplyBoth(journal, id));
    ASSERT_EQ(journal.Commit(id, batch.modules, batch.probes), S_OK);
}

std::unique_ptr<ChangeJournal> Open(const fs::path& dir)
{
    auto journal = File::Open((dir / L"journal").native());
    auto fields = File::Open((dir / L"fields").native());
    if (!journal || !fields)
        return {};
    return std::make_unique<ChangeJournal>(std::move(journal).Value(), std::move(fields).Value());
}

class JournalTest : public testing::Test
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
        journal = Open(dir);
        ASSERT_NE(journal, nullptr);
    }
    void TearDown() override
    {
        journal.reset();
        if (token.size() == 38 && dir.filename() == token)
            fs::remove_all(dir);
    }
    std::wstring token;
    fs::path dir;
    std::unique_ptr<ChangeJournal> journal;
};

void Check(ChangeJournal& journal, FieldKey key, FieldValue expected)
{
    const auto actual = journal.ReadField(key);
    ASSERT_TRUE(actual.Ok());
    EXPECT_EQ(actual.Value(), expected);
}

TEST_F(JournalTest, PersistThreeProbeOutcomesByBuildAndCapability)
{
    auto target = Batch{}.modules[0].target;
    const CapabilityProbe probes[] = {{target, 1, ProbeOutcome::Verified, 7, 0},
                                      {target, 2, ProbeOutcome::Unsupported, 0, 1},
                                      {target, 4, ProbeOutcome::Failed, 0, 0}};
    ASSERT_EQ(journal->RecordProbes(probes), S_OK);
    journal.reset();
    journal = Open(dir);
    ASSERT_NE(journal, nullptr);
    for (const auto& expected : probes)
    {
        const auto result = journal->LookupProbe(target, expected.capability);
        ASSERT_TRUE(result.Ok());
        EXPECT_EQ(result.Value().outcome, expected.outcome);
        EXPECT_EQ(result.Value().evidence, expected.evidence);
        EXPECT_EQ(result.Value().fallback, expected.fallback);
    }
    ++target.buildRevision;
    EXPECT_EQ(journal->LookupProbe(target, 1).Error(), HRESULT_FROM_WIN32(ERROR_RETRY));
}

TEST_F(JournalTest, ProbeAndBaselineMustStillMatchAtCommit)
{
    Batch b;
    auto& probe = b.probes[0];
    probe.outcome = ProbeOutcome::Failed;
    EXPECT_EQ(journal->Preflight(1, b.modules, b.probes), HRESULT_FROM_WIN32(ERROR_RETRY));
    probe.outcome = ProbeOutcome::Unsupported;
    EXPECT_EQ(journal->Begin(1, b.modules, b.probes), HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
    probe.outcome = ProbeOutcome::Verified;
    EXPECT_EQ(journal->Preflight(1, b.modules, b.probes), S_OK);
    ++b.modules[0].target.build;
    EXPECT_EQ(journal->Begin(1, b.modules, b.probes), HRESULT_FROM_WIN32(ERROR_RETRY));
    ++probe.target.build;
    ASSERT_EQ(journal->Begin(1, b.modules, b.probes), S_OK);
    ApplyBoth(*journal, 1);
    ++probe.target.adapterVersion;
    EXPECT_EQ(journal->Commit(1, b.modules, b.probes), HRESULT_FROM_WIN32(ERROR_RETRY));
    EXPECT_EQ(journal->Cancel(1), S_OK);
    Check(*journal, kFirst, {});
    Check(*journal, kSecond, {});
    b.modules[0].profile.revision = 1;
    EXPECT_EQ(journal->Preflight(2, b.modules, b.probes), kConflict);
}

TEST_F(JournalTest, ConcurrentWritersLateAndRepeatedReceipts)
{
    Batch b;
    std::array<HRESULT, 2> results{};
    std::thread other([&] { results[0] = journal->Begin(1, b.modules, b.probes); });
    results[1] = journal->Begin(1, b.modules, b.probes);
    other.join();
    std::ranges::sort(results);
    EXPECT_EQ(results[0], HRESULT_FROM_WIN32(ERROR_BUSY));
    ASSERT_EQ(results[1], S_OK);
    EXPECT_FALSE(Open(dir));
    EXPECT_EQ(journal->Acknowledge({1, 1}), kConflict);
    ASSERT_TRUE(journal->ApplyNext(1).Ok());
    EXPECT_EQ(journal->Acknowledge({1, 2}), kConflict);
    EXPECT_EQ(journal->Acknowledge({2, 1}), kConflict);
    ASSERT_EQ(journal->Acknowledge({1, 1}), S_OK);
    EXPECT_EQ(journal->Acknowledge({1, 1}), S_FALSE);
    EXPECT_EQ(journal->Commit(1, b.modules, b.probes), HRESULT_FROM_WIN32(ERROR_IO_INCOMPLETE));
    ASSERT_TRUE(journal->ApplyNext(1).Ok());
    ASSERT_EQ(journal->Acknowledge({1, 2}), S_OK);
    ASSERT_EQ(journal->Commit(1, b.modules, b.probes), S_OK);
    EXPECT_EQ(journal->Acknowledge({1, 2}), kConflict);
    EXPECT_EQ(journal->Begin(1, b.modules, b.probes), kConflict);
    Check(*journal, {1, 0, 99}, {});
    EXPECT_EQ(journal->Rollback(1, 0), kConflict);
    EXPECT_EQ(journal->Rollback(1, 1), S_OK);
    EXPECT_EQ(journal->Rollback(1, 1), kConflict);
    Check(*journal, kFirst, {});
    Check(*journal, kSecond, {});
}

TEST_F(JournalTest, CrashPreservesUserValueConflictSnapshotAndUndo)
{
    Publish(*journal, 10, Batch{});
    Batch b(1, 20);
    ASSERT_EQ(journal->Begin(11, b.modules, b.probes), S_OK);
    ApplyBoth(*journal, 11);
    ASSERT_EQ(journal->WriteUserField(kFirst, Bytes{42}), S_OK);
    journal.reset();
    journal = Open(dir);
    ASSERT_NE(journal, nullptr);
    EXPECT_EQ(journal->Commit(11, b.modules, b.probes), kConflict);
    EXPECT_EQ(journal->Recover(), kConflict);
    journal.reset();
    journal = Open(dir);
    ASSERT_NE(journal, nullptr);
    EXPECT_EQ(journal->Recover(), S_FALSE);
    const auto snapshot = journal->Inspect();
    ASSERT_TRUE(snapshot.Ok());
    EXPECT_EQ(snapshot.Value().revision, 1U);
    EXPECT_EQ(snapshot.Value().undoId, 10U);
    ASSERT_EQ(snapshot.Value().committed.size(), 2U);
    EXPECT_EQ(snapshot.Value().committed.front().target.bytes, Bytes{9});
    EXPECT_EQ(snapshot.Value().conflicts, std::vector<FieldKey>{kFirst});
    Check(*journal, kFirst, {true, {42}, 0});
    Check(*journal, kSecond, {true, {9}, 10});
    EXPECT_EQ(journal->Rollback(10, 1), kConflict);
    Check(*journal, kFirst, {true, {42}, 0});
    Check(*journal, kSecond, {});
}

TEST_F(JournalTest, UninstallRestoresEarliestOriginalAndSkipsReleasedOwnership)
{
    ASSERT_EQ(journal->WriteUserField(kFirst, {}), S_OK);
    Publish(*journal, 1, Batch{});
    Publish(*journal, 2, Batch(1, 15));
    ASSERT_EQ(journal->WriteUserField(kSecond, Bytes{15}), S_OK);
    Batch b(2, 22);
    ASSERT_EQ(journal->Begin(3, b.modules, b.probes), S_OK);
    ASSERT_TRUE(journal->ApplyNext(3).Ok());
    EXPECT_EQ(journal->RestoreBeforeUninstall(), kConflict);
    EXPECT_EQ(journal->RestoreBeforeUninstall(), S_FALSE);
    Check(*journal, kFirst, {true, {}, 0});
    Check(*journal, kSecond, {true, {15}, 0});
}

TEST_F(JournalTest, RejectDuplicateKeysChangedPlanAndNoOpOwnership)
{
    Batch b;
    b.modules[0].fields.push_back(7);
    EXPECT_EQ(journal->Begin(1, b.modules, b.probes), E_INVALIDARG);
    b.modules[0].fields.pop_back();
    ASSERT_EQ(journal->Begin(1, b.modules, b.probes), S_OK);
    ApplyBoth(*journal, 1);
    b.modules[0].profile.optionalFields[99] = {1};
    EXPECT_EQ(journal->Commit(1, b.modules, b.probes), kConflict);
    ASSERT_EQ(journal->Cancel(1), S_OK);
    ASSERT_EQ(journal->WriteUserField(kFirst, Bytes{9}), S_OK);
    ASSERT_EQ(journal->WriteUserField(kSecond, Bytes{9}), S_OK);
    EXPECT_EQ(journal->Begin(2, b.modules, b.probes), S_FALSE);
    EXPECT_EQ(journal->RestoreBeforeUninstall(), S_FALSE);
    Check(*journal, kFirst, {true, {9}, 0});
}

// 在真实存储替换边界注入空间耗尽，不需要填满运行器系统盘。
class QuotaFile final : public File
{
  public:
    explicit QuotaFile(std::unique_ptr<File> file) : m_file(std::move(file)) {}
    gp::Result<Bytes> Read() const noexcept override
    {
        return m_file->Read();
    }
    HRESULT Replace(std::span<const uint8_t> bytes) noexcept override
    {
        ++writes;
        return full || writes == failOn ? kFull : m_file->Replace(bytes);
    }
    bool full = false;
    unsigned failOn = 0;
    unsigned writes = 0;

  private:
    std::unique_ptr<File> m_file;
};

TEST_F(JournalTest, DiskFullBeforeIntentAfterWriteAndDuringRecovery)
{
    journal.reset();
    auto log = std::make_unique<QuotaFile>(File::Open((dir / L"journal").native()).Value());
    auto data = std::make_unique<QuotaFile>(File::Open((dir / L"fields").native()).Value());
    auto* control = log.get();
    auto* values = data.get();
    journal = std::make_unique<ChangeJournal>(std::move(log), std::move(data));
    Batch b;
    control->full = true;
    EXPECT_EQ(journal->Begin(1, b.modules, b.probes), kFull);
    EXPECT_EQ(values->writes, 0U);
    control->full = false;
    ASSERT_EQ(journal->Begin(1, b.modules, b.probes), S_OK);
    ASSERT_TRUE(journal->ApplyNext(1).Ok());
    ASSERT_TRUE(journal->ApplyNext(1).Ok());
    EXPECT_EQ(values->writes, 1U);
    control->full = true;
    EXPECT_EQ(journal->Acknowledge({1, 1}), kFull);
    values->full = true;
    EXPECT_EQ(journal->Cancel(1), kFull);
    EXPECT_EQ(journal->Begin(2, b.modules, b.probes), HRESULT_FROM_WIN32(ERROR_BUSY));
    values->full = false;
    EXPECT_EQ(journal->Recover(), kFull);
    EXPECT_EQ(journal->ReadField(kFirst).Error(), HRESULT_FROM_WIN32(ERROR_BUSY));
    control->full = false;
    EXPECT_EQ(journal->Recover(), S_OK);
    EXPECT_EQ(journal->Recover(), S_FALSE);
    EXPECT_EQ(values->writes, 3U);
    Check(*journal, kFirst, {});
    Publish(*journal, 2, b);
    EXPECT_EQ(journal->Rollback(2, 1), S_OK);
    Check(*journal, kFirst, {});
}

TEST_F(JournalTest, ExecuteRestoresFirstFieldOnSecondWriteOrPublicationFailure)
{
    journal.reset();
    auto log = std::make_unique<QuotaFile>(File::Open((dir / L"journal").native()).Value());
    auto data = std::make_unique<QuotaFile>(File::Open((dir / L"fields").native()).Value());
    auto* control = log.get();
    auto* values = data.get();
    journal = std::make_unique<ChangeJournal>(std::move(log), std::move(data));
    Batch b;
    values->failOn = 2;
    EXPECT_EQ(journal->Execute(1, b.modules, b.probes), kFull);
    Check(*journal, kFirst, {});
    Check(*journal, kSecond, {});
    control->failOn = control->writes + 4;
    EXPECT_EQ(journal->Execute(2, b.modules, b.probes), kFull);
    Check(*journal, kFirst, {});
    Check(*journal, kSecond, {});
    EXPECT_EQ(journal->Execute(3, b.modules, b.probes), S_OK);
    EXPECT_EQ(journal->Rollback(3, 1), S_OK);
    Check(*journal, kFirst, {});
    Check(*journal, kSecond, {});
}

// 子进程直接退出，不运行事务对象析构。每个断点再由两个新进程分别读回。
void Child(const fs::path& dir, wchar_t point, wchar_t pass)
{
    auto journal = Open(dir);
    if (pass == L'L')
    {
        EXPECT_FALSE(journal);
        return;
    }
    ASSERT_NE(journal, nullptr);
    if (pass == L'0')
    {
        Batch b;
        ASSERT_EQ(journal->WriteUserField(kFirst, Bytes{3}), S_OK);
        ASSERT_EQ(journal->Preflight(1, b.modules, b.probes), S_OK);
        if (point >= L'1')
            ASSERT_EQ(journal->Begin(1, b.modules, b.probes), S_OK);
        if (point >= L'2')
            ASSERT_TRUE(journal->ApplyNext(1).Ok());
        if (point >= L'3')
            ASSERT_EQ(journal->Acknowledge({1, 1}), S_OK);
        if (point >= L'4')
        {
            ASSERT_TRUE(journal->ApplyNext(1).Ok());
            ASSERT_EQ(journal->Acknowledge({1, 2}), S_OK);
            ASSERT_EQ(journal->Commit(1, b.modules, b.probes), S_OK);
        }
        ::ExitProcess(73);
    }
    const bool interrupted = point >= L'1' && point <= L'3';
    EXPECT_EQ(journal->Recover(), interrupted && pass == L'1' ? S_OK : S_FALSE);
    const auto state = journal->Inspect();
    ASSERT_TRUE(state.Ok());
    EXPECT_FALSE(state.Value().recoveryRequired);
    EXPECT_EQ(state.Value().revision, point == L'4' ? 1U : 0U);
    if (point == L'4')
    {
        Check(*journal, kFirst, {true, {9}, 1});
        Check(*journal, kSecond, {true, {9}, 1});
    }
    else
    {
        Check(*journal, kFirst, {true, {3}, 0});
        Check(*journal, kSecond, {});
    }
}

DWORD RunChild(const std::wstring& token, wchar_t point, wchar_t pass)
{
    wchar_t exe[MAX_PATH]{};
    if (!::GetModuleFileNameW(nullptr, exe, MAX_PATH))
        return 99;
    auto command = std::wstring(L"\"") + exe + L"\" --gtest_filter=JournalProcessTest.FiveInterruptions --gp-case=" +
                   point + pass + token;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!::CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                          &process))
        return 99;
    wil::unique_handle child(process.hProcess), thread(process.hThread);
    DWORD code = 99;
    if (::WaitForSingleObject(child.get(), 15000) == WAIT_OBJECT_0)
        (void)::GetExitCodeProcess(child.get(), &code);
    return code;
}

TEST(JournalProcessTest, FiveInterruptions)
{
    const std::wstring command = ::GetCommandLineW();
    constexpr std::wstring_view marker = L" --gp-case=";
    const auto pos = command.find(marker);
    if (pos != std::wstring::npos)
    {
        const auto args = command.substr(pos + marker.size());
        ASSERT_EQ(args.size(), 40U);
        GUID guid{};
        ASSERT_EQ(::CLSIDFromString(args.c_str() + 2, &guid), S_OK);
        Child(fs::temp_directory_path() / gp::base::core::FormatGuid(guid), args[0], args[1]);
        return;
    }
    for (wchar_t point = L'0'; point <= L'4'; ++point)
    {
        SCOPED_TRACE(static_cast<int>(point));
        GUID guid{};
        ASSERT_EQ(::CoCreateGuid(&guid), S_OK);
        const auto token = gp::base::core::FormatGuid(guid);
        const auto dir = fs::temp_directory_path() / token;
        ASSERT_TRUE(fs::create_directory(dir));
        GP_SCOPE_EXIT
        {
            std::error_code error;
            fs::remove_all(dir, error);
        };
        {
            auto writer = Open(dir);
            ASSERT_NE(writer, nullptr);
            ASSERT_EQ(RunChild(token, point, L'L'), 0U);
        }
        ASSERT_EQ(RunChild(token, point, L'0'), 73U);
        ASSERT_EQ(RunChild(token, point, L'1'), 0U);
        ASSERT_TRUE(fs::copy_file(dir / L"fields", dir / L"baseline"));
        ASSERT_EQ(RunChild(token, point, L'2'), 0U);
        std::ifstream before(dir / L"baseline", std::ios::binary), after(dir / L"fields", std::ios::binary);
        ASSERT_TRUE(before && after);
        EXPECT_TRUE(std::equal(std::istreambuf_iterator<char>(before), {}, std::istreambuf_iterator<char>(after), {}));
    }
}
} // namespace
