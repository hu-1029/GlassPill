#include <gp/base/config/backend.h>
#include <gp/contracts/settings/general.h>
#include <gp/contracts/settings/updates.h>
#include <gp/services/updater/client.h>
#include <gp/version.h>

#include <gtest/gtest.h>

namespace gp::services::updater
{
namespace
{
using namespace std::chrono_literals;
namespace general = contracts::settings::general;
namespace updates = contracts::settings::updates;
constexpr uint32_t kNow = 1'800'000'000;

TEST(UpdaterSchedule, ReservesAttemptBeforeNetworkAndHonorsBoundary)
{
    EXPECT_EQ(kStartupDelay, 5min);
    base::config::ConfigStore store(base::config::CreateMemoryBackend());
    EXPECT_EQ(ReserveBackgroundCheck(store, kNow).ValueOr(1s), 0s);
    EXPECT_EQ(store.Get(updates::kLastCheckUtc), kNow);
    EXPECT_EQ(ReserveBackgroundCheck(store, kNow).ValueOr(0s), 24h);
    EXPECT_EQ(ReserveBackgroundCheck(store, kNow + 86399).ValueOr(0s), 1s);
    EXPECT_EQ(store.Get(updates::kLastCheckUtc), kNow);
    EXPECT_EQ(ReserveBackgroundCheck(store, kNow + 86400).ValueOr(1s), 0s);
    EXPECT_EQ(ReserveBackgroundCheck(store, kNow + 86400 * 3).ValueOr(1s), 0s);
}

TEST(UpdaterSchedule, DisabledOrUnableToPersistNeverGrantsRequest)
{
    base::config::ConfigStore store(base::config::CreateMemoryBackend());
    ASSERT_EQ(store.Set(general::kCheckUpdates, false), S_OK);
    EXPECT_GT(ReserveBackgroundCheck(store, kNow).ValueOr(0s), 0s);
    EXPECT_EQ(store.Get(updates::kLastCheckUtc), 0U);
    ASSERT_EQ(store.Set(general::kCheckUpdates, true), S_OK);
    EXPECT_EQ(ReserveBackgroundCheck(store, kNow).ValueOr(1s), 0s);
    base::config::ConfigStore unavailable(nullptr);
    EXPECT_TRUE(ReserveBackgroundCheck(unavailable, kNow).Failed());
}

TEST(UpdaterSchedule, MalformedSettingsDoNotTriggerNetwork)
{
    base::config::ConfigStore store(base::config::CreateMemoryBackend());
    const base::config::Setting<std::wstring> invalidSwitch{general::kSection, general::kCheckUpdates.key, {}};
    ASSERT_EQ(store.Set(invalidSwitch, std::wstring(L"false")), S_OK);
    EXPECT_TRUE(ReserveBackgroundCheck(store, kNow).Failed());
    EXPECT_EQ(store.Get(updates::kLastCheckUtc), 0U);
    ASSERT_EQ(store.Set(general::kCheckUpdates, true), S_OK);
    const base::config::Setting<std::wstring> invalidTime{
        updates::kLastCheckUtc.section, updates::kLastCheckUtc.key, {}};
    ASSERT_EQ(store.Set(invalidTime, std::wstring(L"yesterday")), S_OK);
    EXPECT_TRUE(ReserveBackgroundCheck(store, kNow).Failed());
}

TEST(UpdaterSchedule, ClockRollbackDefersOnceAndRebases)
{
    base::config::ConfigStore store(base::config::CreateMemoryBackend());
    ASSERT_EQ(store.Set(updates::kLastCheckUtc, UINT32_MAX), S_OK);
    EXPECT_EQ(ReserveBackgroundCheck(store, kNow).ValueOr(0s), 24h);
    EXPECT_EQ(store.Get(updates::kLastCheckUtc), kNow);
    EXPECT_EQ(ReserveBackgroundCheck(store, kNow + 86400).ValueOr(1s), 0s);
}

TEST(UpdaterSchedule, HintIsVersionScopedAndManualCheckDoesNotConsumeCooldown)
{
    base::config::ConfigStore store(base::config::CreateMemoryBackend());
    ASSERT_EQ(store.Set(updates::kAvailableFor, std::wstring(L"old")), S_OK);
    EXPECT_FALSE(HasUpdateHint(store));
    ASSERT_EQ(store.Set(updates::kAvailableFor, std::wstring(GP_VERSION_WSTRING)), S_OK);
    EXPECT_TRUE(HasUpdateHint(store));
    ASSERT_EQ(store.Set(general::kCheckUpdates, false), S_OK);
    EXPECT_FALSE(HasUpdateHint(store));
    std::stop_source stop;
    stop.request_stop();
    EXPECT_EQ(CheckStable(store, stop.get_token()).Error(), HRESULT_FROM_WIN32(ERROR_CANCELLED));
    EXPECT_EQ(store.Get(updates::kLastCheckUtc), 0U);
    EXPECT_EQ(store.Get(updates::kAvailableFor), GP_VERSION_WSTRING);
}

TEST(UpdaterSession, NeverLaunchesBeforeVerificationOrAfterCancellation)
{
    UpdateSession session;
    EXPECT_EQ(E_ACCESSDENIED, session.Install({}));
    std::stop_source stop;
    stop.request_stop();
    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_CANCELLED), session.Download({}, {}, stop.get_token()));
    EXPECT_EQ(E_ACCESSDENIED, session.Install({}));
}

TEST(UpdaterSchedule, StartupCanBeStoppedBeforeFirstCheck)
{
    base::config::ConfigStore store(base::config::CreateMemoryBackend());
    {
        BackgroundChecks checks;
        ASSERT_EQ(checks.Start(store), S_OK);
        EXPECT_EQ(checks.Start(store), S_FALSE);
    }
    EXPECT_EQ(store.Get(updates::kLastCheckUtc), 0U);
}
} // namespace
} // namespace gp::services::updater
