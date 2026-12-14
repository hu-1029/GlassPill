#include <gp/contracts/ids/ids.h>
#include <gp/contracts/settings/general.h>
#include <gp/engine/safety/safe_mode.h>

#include <gtest/gtest.h>

#include <array>

namespace
{
using namespace gp::engine::safety;
using Reason = gp::contracts::ipc::SafeModeReason;

TEST(SafeModeTest, AllCombinations)
{
    // 从低位到高位依次为 Shift、强制设置、达到阈值、系统版本不支持。
    constexpr std::array expected{
        Reason::None,
        Reason::ShiftKey,
        Reason::UserForced,
        Reason::UserForced,
        Reason::CrashLoop,
        Reason::CrashLoop,
        Reason::CrashLoop,
        Reason::CrashLoop,
        Reason::UnsupportedBuild,
        Reason::UnsupportedBuild,
        Reason::UnsupportedBuild,
        Reason::UnsupportedBuild,
        Reason::UnsupportedBuild,
        Reason::UnsupportedBuild,
        Reason::UnsupportedBuild,
        Reason::UnsupportedBuild,
    };
    for (size_t mask = 0; mask < expected.size(); ++mask)
    {
        SCOPED_TRACE(mask);
        const auto decision =
            EvaluateSafeMode({(mask & 4U) ? 3U : 2U, (mask & 1U) != 0, (mask & 2U) != 0, (mask & 8U) == 0});
        EXPECT_EQ(expected[mask], decision.reason);
        EXPECT_EQ(expected[mask] != Reason::None, decision.active);
    }
    EXPECT_EQ(Reason::CrashLoop, EvaluateSafeMode({4U}).reason);
    EXPECT_EQ(Reason::None, EvaluateSafeMode({}).reason);
}

TEST(SafeModeTest, ReadsSettingsAndPreviousFailuresWithoutArming)
{
    gp::base::config::ConfigStore store(gp::base::config::CreateMemoryBackend());
    CrashGuard guard(store, 1U);
    gp::base::os::OsInfo os;
    os.build = gp::contracts::ids::kMinimumBuild - 1U;
    ASSERT_EQ(S_OK, store.Set(gp::contracts::settings::general::kForceSafeMode, true));
    const auto before = ReadSafeModeInputs(guard, store, os);
    ASSERT_TRUE(before.Ok());
    EXPECT_TRUE(before.Value().forceSafeMode);
    EXPECT_FALSE(before.Value().buildSupported);
    EXPECT_EQ(0U, before.Value().crashCount);
    ASSERT_EQ(S_OK, guard.Arm());
    ++os.build;
    const auto after = ReadSafeModeInputs(guard, store, os);
    ASSERT_TRUE(after.Ok());
    EXPECT_TRUE(after.Value().buildSupported);
    EXPECT_EQ(1U, after.Value().crashCount);
    EXPECT_EQ(Reason::CrashLoop, EvaluateSafeMode(after.Value()).reason);
}
} // namespace
