#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/registry.h>
#include <gp/engine/safety/crash_guard.h>

#include <gtest/gtest.h>

#include <objbase.h>

namespace
{
using namespace gp::engine::safety;
using namespace gp::base::config;

TEST(CrashGuardTest, PersistsAcrossStartsAndClearsOnNormalShutdown)
{
    GUID guid{};
    ASSERT_EQ(S_OK, ::CoCreateGuid(&guid));
    const auto id = gp::base::core::FormatGuid(guid);
    ASSERT_FALSE(id.empty());
    const auto root = L"Software\\GlassPill.Test\\" + id;
    const auto cleanup =
        gp::base::core::MakeScopeExit([&]() noexcept { ::RegDeleteTreeW(HKEY_CURRENT_USER, root.c_str()); });
    ConfigStore store(CreateRegistryBackend(HKEY_CURRENT_USER, root));
    {
        CrashGuard guard(store);
        EXPECT_FALSE(guard.IsCrashLoop());
        ASSERT_EQ(S_OK, guard.Arm());
        ASSERT_EQ(S_OK, guard.Arm());
        EXPECT_FALSE(guard.IsCrashLoop());
        ASSERT_EQ(S_OK, guard.Arm());
        EXPECT_TRUE(guard.IsCrashLoop());
    }

    CrashGuard next(store);
    EXPECT_TRUE(next.IsCrashLoop());
    const auto key = gp::base::os::RegKey::Open(HKEY_CURRENT_USER, root + L"\\Runtime");
    ASSERT_TRUE(key.Ok());
    EXPECT_EQ(3U, key.Value().ReadDword(L"ConsecutiveFailures").ValueOr(99U));
    ASSERT_EQ(S_OK, next.Disarm());
    EXPECT_FALSE(next.IsCrashLoop());
    EXPECT_EQ(0U, key.Value().ReadDword(L"ConsecutiveFailures").ValueOr(99U));
}

TEST(CrashGuardTest, StablePeriodClearsCounterAndDisarmCancelsTimer)
{
    ConfigStore store(CreateMemoryBackend());
    CrashGuard guard(store, 1U, 100U);
    ASSERT_EQ(S_OK, guard.Arm());
    EXPECT_TRUE(guard.IsCrashLoop());
    const auto deadline = ::GetTickCount64() + 5000ULL;
    while (guard.IsCrashLoop() && ::GetTickCount64() < deadline)
    {
        ::Sleep(10);
    }
    EXPECT_EQ(0U, guard.FailureCount().ValueOr(99U));

    ASSERT_EQ(S_OK, guard.Arm());
    ASSERT_EQ(S_OK, guard.Disarm());
    CrashGuard next(store);
    ASSERT_EQ(S_OK, next.Arm());
    ::Sleep(200);
    EXPECT_EQ(1U, next.FailureCount().ValueOr(99U));
}

TEST(CrashGuardTest, SaturatesAndDoesNotOverwriteUnreadableCounts)
{
    ConfigStore store(CreateMemoryBackend());
    constexpr Setting<uint32_t> count{L"Runtime", L"ConsecutiveFailures", 0U};
    ASSERT_EQ(S_OK, store.Set(count, UINT32_MAX));
    CrashGuard guard(store);
    ASSERT_EQ(S_OK, guard.Arm());
    EXPECT_EQ(UINT32_MAX, store.Get(count));
    ASSERT_EQ(S_OK, guard.Disarm());

    const Setting<std::wstring> invalid{count.section, count.key, {}};
    ASSERT_EQ(S_OK, store.Set(invalid, std::wstring(L"invalid")));
    EXPECT_TRUE(FAILED(guard.Arm()));
    EXPECT_EQ(L"invalid", store.Get(invalid));
}
} // namespace
