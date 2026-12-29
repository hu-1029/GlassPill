#include <gp/services/catalog/catalog.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <semaphore>

namespace
{
using namespace gp::services::catalog;
using namespace gp::contracts::ipc;
using namespace std::chrono_literals;
using Origin = CatalogOrigin;
constexpr auto kApps = CatalogKind::Applications;
constexpr auto kDesk = CatalogKind::Desktop;
constexpr auto kMissing = HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
constexpr auto kOffline = HRESULT_FROM_WIN32(ERROR_NOT_READY);
constexpr settings::ProfileTarget kTarget{kCatalogModule, 22621, 1, IMAGE_FILE_MACHINE_AMD64, 1, kAdapterVersion, 0};

struct FixtureData
{
    std::vector<SourceItem> apps{{Origin::Application, L"A", L"private-a", L"Name"},
                                 {Origin::Packaged, L"B", L"private-b", L"Name"}};
    std::vector<SourceItem> desktop{{Origin::Personal, L"1", L"private-1", L"Name"},
                                    {Origin::PublicDesktop, L"1", L"private-2", L"Name"},
                                    {Origin::Virtual, L"3", L"private-3", L"Virtual"},
                                    {Origin::Personal, L"4", L"private-4", L"Disk", kOffline}};
    std::atomic<int> watchers{}, scans{}, loads{}, opens{};
    std::atomic<bool> block{};
    std::binary_semaphore started{0}, resume{0};
    std::counting_semaphore<> appsReady{0}, deskReady{0};
    HRESULT scanStatus = S_OK;
    HRESULT iconStatus = S_OK;
    HRESULT openStatus = S_OK;
    std::wstring opened;
};

struct TestSource final : Source
{
    explicit TestSource(FixtureData& data) : m_data(data) {}
    HRESULT Subscribe(uint64_t) noexcept override
    {
        ++m_data.watchers;
        return S_OK;
    }
    void Unsubscribe() noexcept override
    {
        --m_data.watchers;
    }
    HRESULT Enumerate(CatalogKind kind, std::stop_token, std::vector<SourceItem>& items) noexcept override
    {
        ++m_data.scans;
        items = kind == kApps ? m_data.apps : m_data.desktop;
        return m_data.scanStatus;
    }
    HRESULT Decode(const SourceItem&, uint32_t pixels, CatalogIcon& image) noexcept override
    {
        ++m_data.loads;
        if (m_data.block.exchange(false))
        {
            m_data.started.release();
            if (!m_data.resume.try_acquire_for(5s))
                return E_ABORT;
        }
        image.width = image.height = pixels;
        image.bgra.resize(pixels * pixels * 4U);
        return m_data.iconStatus;
    }
    HRESULT Open(const SourceItem& item) noexcept override
    {
        ++m_data.opens;
        m_data.opened = item.locator;
        return m_data.openStatus;
    }
    FixtureData& m_data;
};

class CatalogTest : public testing::Test
{
  protected:
    FixtureData data;
    std::vector<settings::CapabilityProbe> probes;
    std::unique_ptr<Catalog> catalog;
    Options options;

    void SetUp() override
    {
        for (auto bit : {Applications, Desktop, Icons, Launch})
            probes.push_back({kTarget, bit, settings::ProbeOutcome::Verified, 123});
        options.session = 42;
        options.revision = 7;
        options.target = kTarget;
        options.changed = [this](CatalogKind kind, HRESULT) {
            (kind == kApps ? data.appsReady : data.deskReady).release();
        };
    }

    HRESULT Start()
    {
        auto result = Catalog::Start(std::make_unique<TestSource>(data), options, probes);
        if (!result)
            return result.Error();
        catalog = std::move(result).Value();
        return data.appsReady.try_acquire_for(5s) && data.deskReady.try_acquire_for(5s) ? S_OK : E_ABORT;
    }

    Snapshot Read(CatalogKind kind)
    {
        auto result = catalog->Read(kind);
        EXPECT_EQ(result.Error(), S_OK);
        return result ? result.Value() : std::make_shared<const CatalogSnapshot>();
    }

    gp::Result<Image> Load(CatalogRef ref, uint32_t pixels)
    {
        auto ticket = catalog->Request({ref, pixels});
        if (!ticket)
            return gp::Fail(ticket.Error());
        if (ticket.Value().wait_for(5s) != std::future_status::ready)
            return gp::Fail(E_ABORT);
        return ticket.Value().get();
    }

    void TearDown() override
    {
        catalog.reset();
        EXPECT_EQ(data.watchers.load(), 0);
    }
};

TEST_F(CatalogTest, ThousandEntriesLazyAndDeduplicated)
{
    for (int i = 2; i < 1000; ++i)
        data.apps.push_back({Origin::Application, std::to_wstring(i), L"private", L"Name"});
    data.apps[2].availability = kMissing;
    data.apps[3].availability = kOffline;
    data.apps.push_back(data.apps.front());
    ASSERT_EQ(Start(), S_OK);
    auto snapshot = Read(kApps);
    ASSERT_EQ(snapshot->entries.size(), 1000U);
    EXPECT_EQ(Read(kApps), snapshot);
    EXPECT_EQ(data.loads.load(), 0);
    EXPECT_EQ(data.watchers.load(), 1);
    const auto& entries = snapshot->entries;
    EXPECT_EQ(entries[0].displayName, entries[1].displayName);
    EXPECT_NE(entries[0].ref.target, entries[1].ref.target);
    EXPECT_EQ(entries[1].origin, Origin::Packaged);
    EXPECT_EQ(Load(entries[2].ref, 32).Error(), kMissing);
    EXPECT_EQ(Load(entries[3].ref, 32).Error(), kOffline);
    EXPECT_EQ(data.loads.load(), 0);
    for (int i = 0; i < 30; ++i)
        EXPECT_TRUE(SUCCEEDED(catalog->Refresh(kApps)));
    ASSERT_TRUE(data.appsReady.try_acquire_for(5s));
    EXPECT_EQ(data.scans.load(), 3);
    EXPECT_EQ(Read(kApps)->entries[0].ref.target, entries[0].ref.target);
    EXPECT_EQ(data.opens.load(), 0);
}

TEST_F(CatalogTest, DockLauncherAndWidgetShareInFlightAndCachedIcons)
{
    ASSERT_EQ(Start(), S_OK);
    const auto ref = Read(kApps)->entries[0].ref;
    data.block = true;
    auto dock = catalog->Request({ref, 32});
    ASSERT_TRUE(dock);
    ASSERT_TRUE(data.started.try_acquire_for(5s));
    auto launcher = catalog->Request({ref, 32});
    auto widget = catalog->Request({ref, 32});
    data.resume.release();
    ASSERT_TRUE(launcher && widget);
    const auto& image = dock.Value().get();
    ASSERT_TRUE(image);
    EXPECT_EQ(image.Value(), launcher.Value().get().Value());
    EXPECT_EQ(image.Value(), widget.Value().get().Value());
    EXPECT_EQ(image.Value(), Load(ref, 32).Value());
    EXPECT_EQ(data.loads.load(), 1);
    EXPECT_TRUE(Load(ref, 48));
    EXPECT_EQ(data.loads.load(), 2);
    EXPECT_EQ(Load(ref, 0).Error(), E_INVALIDARG);
    EXPECT_EQ(Load(ref, kMaxIconPixels + 1).Error(), E_INVALIDARG);
}

TEST_F(CatalogTest, DeletionCannotRepopulateEvenAfterReinsert)
{
    ASSERT_EQ(Start(), S_OK);
    const auto old = Read(kApps)->entries[0].ref;
    data.block = true;
    auto ticket = catalog->Request({old, 32});
    ASSERT_TRUE(ticket);
    ASSERT_TRUE(data.started.try_acquire_for(5s));
    auto saved = data.apps;
    data.apps.clear();
    ASSERT_EQ(catalog->Refresh(kApps), S_OK);
    ASSERT_TRUE(data.appsReady.try_acquire_for(5s));
    EXPECT_TRUE(Read(kApps)->entries.empty());
    data.apps = saved;
    ASSERT_EQ(catalog->Refresh(kApps), S_OK);
    ASSERT_TRUE(data.appsReady.try_acquire_for(5s));
    data.resume.release();
    EXPECT_EQ(ticket.Value().get().Error(), kStaleCatalog);
    EXPECT_EQ(catalog->CachedBytes().Value(), 0U);
    EXPECT_EQ(Load(old, 32).Error(), kStaleCatalog);
    auto fresh = Read(kApps)->entries[0].ref;
    EXPECT_NE(old.target, fresh.target);
    EXPECT_TRUE(Load(fresh, 32));
    EXPECT_EQ(data.loads.load(), 2);
}

TEST_F(CatalogTest, LogoutCancelsQueuedAndInFlightWork)
{
    ASSERT_EQ(Start(), S_OK);
    const auto ref = Read(kDesk)->entries[0].ref;
    data.block = true;
    auto first = catalog->Request({ref, 32});
    ASSERT_TRUE(first);
    ASSERT_TRUE(data.started.try_acquire_for(5s));
    auto queued = catalog->Request({ref, 16});
    ASSERT_TRUE(queued);
    // 排队请求先收到取消，随后允许仍在解码的请求返回。
    auto release = std::async(std::launch::async, [&] {
        auto status = queued.Value().wait_for(4s);
        data.resume.release();
        return status;
    });
    catalog.reset();
    EXPECT_EQ(release.get(), std::future_status::ready);
    EXPECT_EQ(queued.Value().get().Error(), HRESULT_FROM_WIN32(ERROR_CANCELLED));
    EXPECT_EQ(first.Value().get().Error(), HRESULT_FROM_WIN32(ERROR_CANCELLED));
    EXPECT_EQ(data.loads.load(), 1);
    EXPECT_EQ(data.watchers.load(), 0);
}

TEST_F(CatalogTest, ByteLimitEvictionReloadAndOversize)
{
    EXPECT_EQ(options.iconBytes, 33554432U);
    options.iconBytes = 32 * 32 * 4 + 16 * 16 * 4;
    ASSERT_EQ(Start(), S_OK);
    auto ref = Read(kApps)->entries[0].ref;
    auto other = Read(kDesk)->entries[0].ref;
    ASSERT_TRUE(Load(ref, 32));
    ASSERT_TRUE(Load(ref, 16));
    ASSERT_TRUE(Load(ref, 32));
    ASSERT_TRUE(Load(other, 16));
    EXPECT_EQ(catalog->CachedBytes().Value(), options.iconBytes);
    ASSERT_TRUE(Load(ref, 32));
    EXPECT_EQ(data.loads.load(), 3);
    ASSERT_TRUE(Load(ref, 16));
    EXPECT_EQ(data.loads.load(), 4);
    EXPECT_EQ(Load(ref, 48).Error(), HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE));
    EXPECT_EQ(catalog->CachedBytes().Value(), options.iconBytes);
}

TEST_F(CatalogTest, PersonalAndPublicNamesDoNotCollide)
{
    ASSERT_EQ(Start(), S_OK);
    auto desktop = Read(kDesk);
    const auto& entries = desktop->entries;
    ASSERT_EQ(entries.size(), 4U);
    EXPECT_EQ(entries[0].displayName, entries[1].displayName);
    EXPECT_NE(entries[0].ref.target, entries[1].ref.target);
    EXPECT_NE(entries[0].ref.target, Read(kApps)->entries[0].ref.target);
}

TEST_F(CatalogTest, DesktopRenamePreservesIdentityAndLeavesAppsUntouched)
{
    ASSERT_EQ(Start(), S_OK);
    auto desktop = Read(kDesk);
    auto apps = Read(kApps);
    data.desktop[0].displayName = L"Renamed";
    data.desktop[0].locator = L"new-private";
    ASSERT_EQ(catalog->Refresh(kDesk), S_OK);
    ASSERT_TRUE(data.deskReady.try_acquire_for(5s));
    auto current = Read(kDesk);
    EXPECT_EQ(Read(kApps), apps);
    EXPECT_EQ(desktop->entries[0].displayName, L"Name");
    EXPECT_EQ(current->entries[0].displayName, L"Renamed");
    EXPECT_EQ(current->entries[0].ref.target, desktop->entries[0].ref.target);
    CatalogOpen open{sizeof(CatalogOpen), 1, 1, 7, desktop->entries[0].ref};
    EXPECT_EQ(catalog->Dispatch(open, sizeof(open), Intent::UserAction), kStaleCatalog);
    open.item = current->entries[0].ref;
    EXPECT_EQ(catalog->Dispatch(open, sizeof(open), Intent::UserAction), S_OK);
    EXPECT_EQ(data.opened, L"new-private");
}

TEST_F(CatalogTest, VirtualDesktopItemUsesSameContract)
{
    ASSERT_EQ(Start(), S_OK);
    const auto item = Read(kDesk)->entries[2];
    EXPECT_EQ(item.origin, Origin::Virtual);
    ASSERT_TRUE(Load(item.ref, 16));
    CatalogOpen open{sizeof(CatalogOpen), 1, 1, 7, item.ref};
    EXPECT_EQ(catalog->Dispatch(open, sizeof(open), Intent::UserAction), S_OK);
    EXPECT_EQ(data.opened, L"private-3");
}

TEST_F(CatalogTest, OfflineVolumeRejectsUntilRefreshed)
{
    ASSERT_EQ(Start(), S_OK);
    CatalogOpen open{sizeof(CatalogOpen), 1, 1, 7, Read(kDesk)->entries[3].ref};
    EXPECT_EQ(catalog->Dispatch(open, sizeof(open), Intent::UserAction), kOffline);
    EXPECT_EQ(Load(open.item, 16).Error(), kOffline);
    EXPECT_EQ(data.opens.load(), 0);
    data.desktop[3].availability = S_OK;
    ASSERT_EQ(catalog->Refresh(kDesk), S_OK);
    ASSERT_TRUE(data.deskReady.try_acquire_for(5s));
    open.item = Read(kDesk)->entries[3].ref;
    EXPECT_EQ(catalog->Dispatch(open, sizeof(open), Intent::UserAction), S_OK);
}

TEST_F(CatalogTest, PreviewImportAndReplayCannotOpen)
{
    ASSERT_EQ(Start(), S_OK);
    CatalogOpen open{sizeof(CatalogOpen), 1, 1, 7, Read(kApps)->entries[1].ref};
    for (auto intent : {Intent::Preview, Intent::Import, static_cast<Intent>(99)})
        EXPECT_EQ(catalog->Dispatch(open, sizeof(open), intent), E_ACCESSDENIED);
    EXPECT_EQ(catalog->Dispatch(open, 0, Intent::UserAction), E_INVALIDARG);
    ++open.item.session;
    EXPECT_EQ(catalog->Dispatch(open, sizeof(open), Intent::UserAction), E_ACCESSDENIED);
    --open.item.session;
    EXPECT_EQ(data.opens.load(), 0);
    data.openStatus = E_FAIL;
    EXPECT_EQ(catalog->Dispatch(open, sizeof(open), Intent::UserAction), E_FAIL);
    EXPECT_EQ(catalog->Dispatch(open, sizeof(open), Intent::UserAction), kStaleCatalog);
    data.openStatus = S_OK;
    ++open.requestId;
    EXPECT_EQ(catalog->Dispatch(open, sizeof(open), Intent::UserAction), S_OK);
    EXPECT_EQ(data.opens.load(), 2);
}

TEST_F(CatalogTest, ProbeBuildAndCapabilityMustMatch)
{
    ++options.target.build;
    EXPECT_EQ(Start(), HRESULT_FROM_WIN32(ERROR_RETRY));
    EXPECT_EQ(data.watchers.load(), 0);
    options.target = kTarget;
    probes[2].outcome = settings::ProbeOutcome::Failed;
    probes[3].outcome = settings::ProbeOutcome::Unsupported;
    ASSERT_EQ(Start(), S_OK);
    CatalogOpen open{sizeof(CatalogOpen), 1, 1, 7, Read(kApps)->entries[0].ref};
    EXPECT_EQ(catalog->LookupProbe(kTarget, Icons).Value().outcome, settings::ProbeOutcome::Failed);
    EXPECT_EQ(catalog->LookupProbe(kTarget, Launch).Value().outcome, settings::ProbeOutcome::Unsupported);
    EXPECT_EQ(catalog->LookupProbe(kTarget, Applications).Value().outcome, settings::ProbeOutcome::Verified);
    auto changed = kTarget;
    ++changed.buildRevision;
    EXPECT_EQ(catalog->LookupProbe(changed, Applications).Error(), HRESULT_FROM_WIN32(ERROR_RETRY));
    EXPECT_EQ(Load(open.item, 32).Error(), HRESULT_FROM_WIN32(ERROR_RETRY));
    EXPECT_EQ(catalog->Dispatch(open, sizeof(open), Intent::UserAction), HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
    EXPECT_EQ(data.opens.load(), 0);
    EXPECT_EQ(data.loads.load(), 0);
}

TEST_F(CatalogTest, FailedRefreshAndDecodeRecoverWithoutPrivatePaths)
{
    ASSERT_EQ(Start(), S_OK);
    auto ref = Read(kApps)->entries[0].ref;
    data.iconStatus = E_FAIL;
    for (int i = 0; i < 2; ++i)
        EXPECT_EQ(Load(ref, 32).Error(), E_FAIL);
    data.iconStatus = S_OK;
    ASSERT_TRUE(Load(ref, 32));
    data.scanStatus = E_FAIL;
    ASSERT_EQ(catalog->Refresh(kApps), S_OK);
    ASSERT_TRUE(data.appsReady.try_acquire_for(5s));
    EXPECT_EQ(catalog->Read(kApps).Error(), E_FAIL);
    EXPECT_EQ(catalog->CachedBytes().Value(), 0U);
    data.scanStatus = S_OK;
    data.apps[0].displayName = L"private\\app";
    ASSERT_EQ(catalog->Refresh(kApps), S_OK);
    ASSERT_TRUE(data.appsReady.try_acquire_for(5s));
    EXPECT_EQ(catalog->Read(kApps).Error(), HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    data.apps[0].displayName = L"Name";
    ASSERT_EQ(catalog->Refresh(kApps), S_OK);
    ASSERT_TRUE(data.appsReady.try_acquire_for(5s));
    EXPECT_TRUE(Load(Read(kApps)->entries[0].ref, 32));
    catalog.reset();
    EXPECT_EQ(data.watchers.load(), 0);
}
} // namespace
