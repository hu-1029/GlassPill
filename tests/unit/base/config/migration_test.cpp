#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/config/migration.h>

#include <gtest/gtest.h>

#include <vector>

namespace
{

using gp::base::config::ConfigStore;
using gp::base::config::CreateMemoryBackend;
using gp::base::config::kSchemaVersionSetting;
using gp::base::config::MigrationRunner;
using gp::base::config::Setting;

TEST(MigrationRunnerTest, RunsSequentialMigrationsAndSkipsWhenUpToDate)
{
    ConfigStore store(CreateMemoryBackend());
    constexpr Setting<uint32_t> kValue{L"General", L"Value", 0U};

    ASSERT_TRUE(SUCCEEDED(store.Set(kSchemaVersionSetting, 1U)));
    ASSERT_TRUE(SUCCEEDED(store.Set(kValue, 10U)));

    std::vector<uint32_t> executedFrom;
    MigrationRunner runner;
    runner.Register(1U, [&](ConfigStore& s) -> HRESULT {
        executedFrom.push_back(1U);
        return s.Set(kValue, s.Get(kValue) + 5U);
    });
    runner.Register(2U, [&](ConfigStore& s) -> HRESULT {
        executedFrom.push_back(2U);
        return s.Set(kValue, s.Get(kValue) * 2U);
    });

    // 1 -> 2 -> 3 依次执行
    ASSERT_TRUE(SUCCEEDED(runner.Run(store, 3U)));
    EXPECT_EQ(store.Get(kSchemaVersionSetting), 3U);
    EXPECT_EQ(store.Get(kValue), 30U);
    ASSERT_EQ(executedFrom.size(), 2U);
    EXPECT_EQ(executedFrom[0], 1U);
    EXPECT_EQ(executedFrom[1], 2U);

    // 已是最新版本时不再执行任何迁移步骤
    executedFrom.clear();
    ASSERT_TRUE(SUCCEEDED(runner.Run(store, 3U)));
    EXPECT_TRUE(executedFrom.empty());
    EXPECT_EQ(store.Get(kValue), 30U);
}

TEST(MigrationRunnerTest, StopsAtFailedStepWithoutRollingBackCompletedSteps)
{
    ConfigStore store(CreateMemoryBackend());
    constexpr Setting<uint32_t> kFlag{L"General", L"Step1Done", 0U};
    ASSERT_TRUE(SUCCEEDED(store.Set(kSchemaVersionSetting, 1U)));

    bool failStep2 = true;
    int step1Runs = 0;
    int step2Runs = 0;

    MigrationRunner runner;
    runner.Register(1U, [&](ConfigStore& s) -> HRESULT {
        ++step1Runs;
        return s.Set(kFlag, 1U);
    });
    runner.Register(2U, [&](ConfigStore&) -> HRESULT {
        ++step2Runs;
        return failStep2 ? E_FAIL : S_OK;
    });

    // 第 2 步失败，版本号停留在 2，第 1 步结果保留
    EXPECT_EQ(runner.Run(store, 3U), E_FAIL);
    EXPECT_EQ(store.Get(kSchemaVersionSetting), 2U);
    EXPECT_EQ(store.Get(kFlag), 1U);
    EXPECT_EQ(step1Runs, 1);
    EXPECT_EQ(step2Runs, 1);

    // 故障恢复后重新运行，从 2 -> 3 续跑，不重复执行 1 -> 2
    failStep2 = false;
    ASSERT_TRUE(SUCCEEDED(runner.Run(store, 3U)));
    EXPECT_EQ(store.Get(kSchemaVersionSetting), 3U);
    EXPECT_EQ(step1Runs, 1);
    EXPECT_EQ(step2Runs, 2);
}

TEST(MigrationRunnerTest, FreshStoreStampsCurrentSchemaVersion)
{
    ConfigStore store(CreateMemoryBackend());
    MigrationRunner runner;
    runner.Register(1U, [](ConfigStore&) -> HRESULT { return S_OK; });

    ASSERT_TRUE(SUCCEEDED(runner.Run(store, 2U)));
    EXPECT_EQ(store.Get(kSchemaVersionSetting), 2U);
}

} // namespace
