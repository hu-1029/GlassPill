#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/config/setting.h>
#include <gp/base/os/os_info.h>
#include <gp/contracts/settings/general.h>
#include <gp/engine/runtime/feature.h>
#include <gp/engine/runtime/feature_context.h>
#include <gp/engine/runtime/feature_manager.h>
#include <gp/engine/runtime/service_registry.h>

#include <gtest/gtest.h>
#include <wil/result.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using gp::base::config::ConfigStore;
using gp::base::config::CreateMemoryBackend;
using gp::base::config::Setting;
using gp::base::os::OsInfo;
using gp::engine::runtime::FeatureContext;
using gp::engine::runtime::FeatureInfo;
using gp::engine::runtime::FeatureManager;
using gp::engine::runtime::FeatureRegistration;
using gp::engine::runtime::FeatureSnapshot;
using gp::engine::runtime::FeatureStatus;
using gp::engine::runtime::IFeature;
using gp::engine::runtime::ServiceRegistry;

inline constexpr std::wstring_view kMockSection = L"MockFeatures";

// 防止优化器消除测试访问违例所需的真实空指针写入指令。
volatile int* volatile g_nullSink = nullptr;

__declspec(noinline) void TriggerAccessViolation()
{
    *g_nullSink = 1;
}

enum class StartMode
{
    ReturnHr,
    ThrowStdException,
    ThrowWilException,
    AccessViolation,
};

struct MockFeatureSpec
{
    std::string id;
    std::wstring displayName = L"Mock Feature";
    std::wstring settingKey;
    bool defaultEnabled = true;
    uint32_t minBuild = 0U;
    uint32_t maxBuild = 0U;
    std::vector<std::string> conflictStorage;
    std::vector<std::string_view> conflictViews;
    StartMode startMode = StartMode::ReturnHr;
    HRESULT startHr = S_OK;
    bool throwOnSettingsChanged = false;
    bool reportFaultOnSettingsChanged = false;
    bool reportFaultOnStop = false;
    std::function<void(FeatureContext&)> onStart;

    uint32_t startCount = 0U;
    uint32_t stopCount = 0U;
    uint32_t settingsChangedCount = 0U;
    FeatureContext* lastContext = nullptr;
    std::vector<std::string>* events = nullptr;

    void SetConflicts(std::initializer_list<std::string_view> ids)
    {
        conflictStorage.clear();
        conflictViews.clear();
        conflictStorage.reserve(ids.size());
        conflictViews.reserve(ids.size());
        for (const std::string_view item : ids)
        {
            conflictStorage.emplace_back(item);
        }
        for (const std::string& stored : conflictStorage)
        {
            conflictViews.emplace_back(stored);
        }
    }

    [[nodiscard]] Setting<bool> EnabledSetting() const noexcept
    {
        return Setting<bool>{kMockSection, settingKey, defaultEnabled};
    }
};

class MockFeature final : public IFeature
{
  public:
    explicit MockFeature(std::shared_ptr<MockFeatureSpec> spec) : m_spec(std::move(spec))
    {
        m_info.id = m_spec->id;
        m_info.displayName = m_spec->displayName;
        m_info.minBuild = m_spec->minBuild;
        m_info.maxBuild = m_spec->maxBuild;
        m_info.conflictsWith = std::span<const std::string_view>(m_spec->conflictViews);
    }

    const FeatureInfo& Info() const noexcept override
    {
        return m_info;
    }

    bool IsEnabledInSettings(const ConfigStore& config) const override
    {
        return config.Get(m_spec->EnabledSetting());
    }

    HRESULT Start(FeatureContext& context) override
    {
        ++m_spec->startCount;
        m_spec->lastContext = &context;
        if (m_spec->events != nullptr)
        {
            m_spec->events->push_back("start:" + m_spec->id);
        }
        if (m_spec->onStart)
        {
            m_spec->onStart(context);
        }

        switch (m_spec->startMode)
        {
        case StartMode::ReturnHr:
            return m_spec->startHr;
        case StartMode::ThrowStdException:
            throw std::runtime_error("mock start std::runtime_error");
        case StartMode::ThrowWilException:
            THROW_HR(m_spec->startHr);
        case StartMode::AccessViolation:
            TriggerAccessViolation();
            return E_FAIL;
        }
        return m_spec->startHr;
    }

    void Stop() noexcept override
    {
        ++m_spec->stopCount;
        if (m_spec->reportFaultOnStop && m_spec->stopCount == 1U)
        {
            m_spec->lastContext->ReportStatus(FeatureStatus::Faulted, E_FAIL);
        }
        if (m_spec->events != nullptr)
        {
            m_spec->events->push_back("stop:" + m_spec->id);
        }
    }

    void OnSettingsChanged(const ConfigStore&) override
    {
        ++m_spec->settingsChangedCount;
        if (m_spec->events != nullptr)
        {
            m_spec->events->push_back("settings:" + m_spec->id);
        }
        if (m_spec->reportFaultOnSettingsChanged)
        {
            m_spec->lastContext->ReportStatus(FeatureStatus::Faulted, E_ACCESSDENIED);
        }
        if (m_spec->throwOnSettingsChanged)
        {
            throw std::runtime_error("mock settings changed failure");
        }
    }

  private:
    std::shared_ptr<MockFeatureSpec> m_spec;
    FeatureInfo m_info;
};

constexpr size_t kMaxMockSlots = 8U;
std::array<std::shared_ptr<MockFeatureSpec>, kMaxMockSlots> g_mockSlots;

template <size_t Slot> std::unique_ptr<IFeature> CreateSlotFeature()
{
    static_assert(Slot < kMaxMockSlots, "Mock slot index out of range.");
    return std::make_unique<MockFeature>(g_mockSlots[Slot]);
}

struct DummyHookService
{
    int installedGroups = 0;
};

class FeatureManagerTest : public testing::Test
{
  protected:
    void SetUp() override
    {
        for (auto& slot : g_mockSlots)
        {
            slot.reset();
        }
        m_osInfo.major = 10U;
        m_osInfo.minor = 0U;
        m_osInfo.build = 22621U;
    }

    void TearDown() override
    {
        for (auto& slot : g_mockSlots)
        {
            slot.reset();
        }
    }

    std::shared_ptr<MockFeatureSpec> BindSlot(size_t slot, std::string id, std::wstring settingKey,
                                              bool defaultEnabled = true)
    {
        auto spec = std::make_shared<MockFeatureSpec>();
        spec->id = std::move(id);
        spec->settingKey = std::move(settingKey);
        spec->defaultEnabled = defaultEnabled;
        spec->events = &m_events;
        g_mockSlots[slot] = spec;
        return spec;
    }

    ServiceRegistry m_services;
    ConfigStore m_config{CreateMemoryBackend()};
    OsInfo m_osInfo;
    std::vector<std::string> m_events;
};

TEST_F(FeatureManagerTest, StartsInOrderAndStopsInReverseOrder)
{
    auto specA = BindSlot(0U, "alpha", L"AlphaEnabled");
    auto specB = BindSlot(1U, "beta", L"BetaEnabled");
    auto specC = BindSlot(2U, "gamma", L"GammaEnabled");

    const FeatureRegistration registrations[] = {
        {"alpha", &CreateSlotFeature<0U>},
        {"beta", &CreateSlotFeature<1U>},
        {"gamma", &CreateSlotFeature<2U>},
    };

    FeatureManager manager(m_services, m_config, m_osInfo);
    manager.Register(registrations);
    ASSERT_EQ(3U, manager.Count());

    manager.StartAll();

    const std::vector<std::string> expectedStart = {"start:alpha", "start:beta", "start:gamma"};
    EXPECT_EQ(expectedStart, m_events);

    const auto snapRunning = manager.Snapshot();
    ASSERT_EQ(3U, snapRunning.size());
    EXPECT_EQ(FeatureStatus::Running, snapRunning[0].status);
    EXPECT_EQ(FeatureStatus::Running, snapRunning[1].status);
    EXPECT_EQ(FeatureStatus::Running, snapRunning[2].status);
    EXPECT_FALSE(manager.HasFaultedFeatures());

    m_events.clear();
    manager.StopAll();

    const std::vector<std::string> expectedStop = {"stop:gamma", "stop:beta", "stop:alpha"};
    EXPECT_EQ(expectedStop, m_events);
    EXPECT_EQ(1U, specA->stopCount);
    EXPECT_EQ(1U, specB->stopCount);
    EXPECT_EQ(1U, specC->stopCount);

    const auto snapStopped = manager.Snapshot();
    EXPECT_EQ(FeatureStatus::Disabled, snapStopped[0].status);
    EXPECT_EQ(FeatureStatus::Disabled, snapStopped[1].status);
    EXPECT_EQ(FeatureStatus::Disabled, snapStopped[2].status);
}

TEST_F(FeatureManagerTest, IsolatesStartFailureCppExceptionAndAccessViolation)
{
    auto okFirst = BindSlot(0U, "ok_first", L"OkFirst");

    auto failHr = BindSlot(1U, "fail_hr", L"FailHr");
    failHr->startMode = StartMode::ReturnHr;
    failHr->startHr = E_FAIL;

    auto throwCpp = BindSlot(2U, "throw_cpp", L"ThrowCpp");
    throwCpp->startMode = StartMode::ThrowStdException;

    auto throwWil = BindSlot(3U, "throw_wil", L"ThrowWil");
    throwWil->startMode = StartMode::ThrowWilException;
    throwWil->startHr = E_ACCESSDENIED;

    auto crashAv = BindSlot(4U, "crash_av", L"CrashAv");
    crashAv->startMode = StartMode::AccessViolation;

    auto okLast = BindSlot(5U, "ok_last", L"OkLast");

    const FeatureRegistration registrations[] = {
        {"ok_first", &CreateSlotFeature<0U>},  {"fail_hr", &CreateSlotFeature<1U>},
        {"throw_cpp", &CreateSlotFeature<2U>}, {"throw_wil", &CreateSlotFeature<3U>},
        {"crash_av", &CreateSlotFeature<4U>},  {"ok_last", &CreateSlotFeature<5U>},
    };

    FeatureManager manager(m_services, m_config, m_osInfo);
    manager.Register(registrations);
    manager.StartAll();

    EXPECT_TRUE(manager.HasFaultedFeatures());

    const auto sFirst = manager.FindSnapshot("ok_first");
    ASSERT_TRUE(sFirst.has_value());
    EXPECT_EQ(FeatureStatus::Running, sFirst->status);
    EXPECT_EQ(S_OK, sFirst->lastError);
    EXPECT_EQ(0U, okFirst->stopCount);

    const auto sFailHr = manager.FindSnapshot("fail_hr");
    ASSERT_TRUE(sFailHr.has_value());
    EXPECT_EQ(FeatureStatus::Faulted, sFailHr->status);
    EXPECT_EQ(E_FAIL, sFailHr->lastError);
    EXPECT_EQ(1U, failHr->stopCount);

    const auto sThrowCpp = manager.FindSnapshot("throw_cpp");
    ASSERT_TRUE(sThrowCpp.has_value());
    EXPECT_EQ(FeatureStatus::Faulted, sThrowCpp->status);
    EXPECT_EQ(E_UNEXPECTED, sThrowCpp->lastError);
    EXPECT_EQ(1U, throwCpp->stopCount);

    const auto sThrowWil = manager.FindSnapshot("throw_wil");
    ASSERT_TRUE(sThrowWil.has_value());
    EXPECT_EQ(FeatureStatus::Faulted, sThrowWil->status);
    EXPECT_EQ(E_ACCESSDENIED, sThrowWil->lastError);
    EXPECT_EQ(1U, throwWil->stopCount);

    const auto sCrashAv = manager.FindSnapshot("crash_av");
    ASSERT_TRUE(sCrashAv.has_value());
    EXPECT_EQ(FeatureStatus::Faulted, sCrashAv->status);
    EXPECT_EQ(HRESULT_FROM_NT(static_cast<HRESULT>(EXCEPTION_ACCESS_VIOLATION)), sCrashAv->lastError);
    EXPECT_EQ(1U, crashAv->stopCount);

    const auto sLast = manager.FindSnapshot("ok_last");
    ASSERT_TRUE(sLast.has_value());
    EXPECT_EQ(FeatureStatus::Running, sLast->status);
    EXPECT_EQ(0U, okLast->stopCount);

    // StopAll 只逆序停止正在运行的功能，不重复调用已 Faulted 功能的 Stop
    m_events.clear();
    manager.StopAll();
    const std::vector<std::string> expectedStop = {"stop:ok_last", "stop:ok_first"};
    EXPECT_EQ(expectedStop, m_events);
    EXPECT_EQ(1U, failHr->stopCount);
    EXPECT_EQ(1U, throwCpp->stopCount);
    EXPECT_EQ(1U, throwWil->stopCount);
    EXPECT_EQ(1U, crashAv->stopCount);
}

TEST_F(FeatureManagerTest, ResolvesConflictsByRegistrationOrderAndStartsStandbyWhenWinnerDisabled)
{
    auto specA = BindSlot(0U, "taskbar_transparency", L"TransparencyEnabled", true);
    specA->SetConflicts({"taskbar_classic"});

    auto specB = BindSlot(1U, "taskbar_classic", L"ClassicEnabled", true);
    specB->SetConflicts({"taskbar_transparency"});

    auto specC = BindSlot(2U, "context_menu", L"ContextMenuEnabled", true);

    const FeatureRegistration registrations[] = {
        {"taskbar_transparency", &CreateSlotFeature<0U>},
        {"taskbar_classic", &CreateSlotFeature<1U>},
        {"context_menu", &CreateSlotFeature<2U>},
    };

    FeatureManager manager(m_services, m_config, m_osInfo);
    manager.Register(registrations);
    manager.StartAll();

    EXPECT_EQ(FeatureStatus::Running, manager.FindSnapshot("taskbar_transparency")->status);
    EXPECT_EQ(FeatureStatus::Conflicted, manager.FindSnapshot("taskbar_classic")->status);
    EXPECT_EQ(FeatureStatus::Running, manager.FindSnapshot("context_menu")->status);
    EXPECT_EQ(1U, specA->startCount);
    EXPECT_EQ(0U, specB->startCount);
    EXPECT_EQ(0U, specB->stopCount);

    // 停用先注册的 A 后执行 ApplySettings：A 停止，原本 Conflicted 的 B 自动启动
    m_events.clear();
    ASSERT_EQ(S_OK, m_config.Set(specA->EnabledSetting(), false));
    manager.ApplySettings(m_config);

    EXPECT_EQ(FeatureStatus::Disabled, manager.FindSnapshot("taskbar_transparency")->status);
    EXPECT_EQ(FeatureStatus::Running, manager.FindSnapshot("taskbar_classic")->status);
    EXPECT_EQ(FeatureStatus::Running, manager.FindSnapshot("context_menu")->status);
    EXPECT_EQ(1U, specA->stopCount);
    EXPECT_EQ(1U, specB->startCount);
    EXPECT_EQ(1U, specC->settingsChangedCount);

    // 重新启用先注册的 A：必须先停止 B 还原系统状态，再启动 A，绝不重叠运行
    m_events.clear();
    ASSERT_EQ(S_OK, m_config.Set(specA->EnabledSetting(), true));
    manager.ApplySettings(m_config);

    const std::vector<std::string> expectedPreempt = {
        "stop:taskbar_classic",
        "start:taskbar_transparency",
        "settings:context_menu",
    };
    EXPECT_EQ(expectedPreempt, m_events);
    EXPECT_EQ(FeatureStatus::Running, manager.FindSnapshot("taskbar_transparency")->status);
    EXPECT_EQ(FeatureStatus::Conflicted, manager.FindSnapshot("taskbar_classic")->status);
}

TEST_F(FeatureManagerTest, MarksBuildMismatchedFeaturesAsUnsupported)
{
    m_osInfo.build = 22621U;

    auto requiresNewer = BindSlot(0U, "future_only", L"FutureOnly", true);
    requiresNewer->minBuild = 26100U;

    auto legacyOnly = BindSlot(1U, "legacy_only", L"LegacyOnly", true);
    legacyOnly->minBuild = 19041U;
    legacyOnly->maxBuild = 22000U;

    auto supportedExact = BindSlot(2U, "exact_22h2", L"Exact22H2", true);
    supportedExact->minBuild = 22621U;
    supportedExact->maxBuild = 22621U;

    const FeatureRegistration registrations[] = {
        {"future_only", &CreateSlotFeature<0U>},
        {"legacy_only", &CreateSlotFeature<1U>},
        {"exact_22h2", &CreateSlotFeature<2U>},
    };

    FeatureManager manager(m_services, m_config, m_osInfo);
    manager.Register(registrations);
    manager.StartAll();

    EXPECT_EQ(FeatureStatus::Unsupported, manager.FindSnapshot("future_only")->status);
    EXPECT_EQ(FeatureStatus::Unsupported, manager.FindSnapshot("legacy_only")->status);
    EXPECT_EQ(FeatureStatus::Running, manager.FindSnapshot("exact_22h2")->status);
    EXPECT_EQ(0U, requiresNewer->startCount);
    EXPECT_EQ(0U, legacyOnly->startCount);
    EXPECT_EQ(1U, supportedExact->startCount);

    // ApplySettings 同样保持 Build 门槛约束
    manager.ApplySettings(m_config);
    EXPECT_EQ(FeatureStatus::Unsupported, manager.FindSnapshot("future_only")->status);
    EXPECT_EQ(FeatureStatus::Unsupported, manager.FindSnapshot("legacy_only")->status);
    EXPECT_EQ(0U, requiresNewer->startCount);
    EXPECT_EQ(0U, legacyOnly->startCount);
    EXPECT_EQ(1U, supportedExact->settingsChangedCount);
}

TEST_F(FeatureManagerTest, TogglesEnableDisableAndRespectsGlobalMasterSwitch)
{
    auto specA = BindSlot(0U, "feature_a", L"FeatureA", true);
    auto specB = BindSlot(1U, "feature_b", L"FeatureB", false);

    const FeatureRegistration registrations[] = {
        {"feature_a", &CreateSlotFeature<0U>},
        {"feature_b", &CreateSlotFeature<1U>},
    };

    FeatureManager manager(m_services, m_config, m_osInfo);
    manager.Register(registrations);
    manager.StartAll();

    EXPECT_EQ(FeatureStatus::Running, manager.FindSnapshot("feature_a")->status);
    EXPECT_EQ(FeatureStatus::Disabled, manager.FindSnapshot("feature_b")->status);
    EXPECT_EQ(1U, specA->startCount);
    EXPECT_EQ(0U, specB->startCount);

    // 禁用 A 并启用 B：A 调用 Stop，B 调用 Start（刚启动的 B 不额外调用 OnSettingsChanged）
    ASSERT_EQ(S_OK, m_config.Set(specA->EnabledSetting(), false));
    ASSERT_EQ(S_OK, m_config.Set(specB->EnabledSetting(), true));
    manager.ApplySettings(m_config);

    EXPECT_EQ(FeatureStatus::Disabled, manager.FindSnapshot("feature_a")->status);
    EXPECT_EQ(FeatureStatus::Running, manager.FindSnapshot("feature_b")->status);
    EXPECT_EQ(1U, specA->stopCount);
    EXPECT_EQ(1U, specB->startCount);
    EXPECT_EQ(0U, specB->settingsChangedCount);

    // 重新启用 A：A 再次调用 Start，已在运行中的 B 收到 OnSettingsChanged
    ASSERT_EQ(S_OK, m_config.Set(specA->EnabledSetting(), true));
    manager.ApplySettings(m_config);

    EXPECT_EQ(FeatureStatus::Running, manager.FindSnapshot("feature_a")->status);
    EXPECT_EQ(FeatureStatus::Running, manager.FindSnapshot("feature_b")->status);
    EXPECT_EQ(2U, specA->startCount);
    EXPECT_EQ(1U, specB->settingsChangedCount);

    // 关闭全局总开关 General.Enabled：按逆序停止全部功能
    m_events.clear();
    ASSERT_EQ(S_OK, m_config.Set(gp::contracts::settings::general::kEnabled, false));
    manager.ApplySettings(m_config);

    const std::vector<std::string> expectedGlobalStop = {"stop:feature_b", "stop:feature_a"};
    EXPECT_EQ(expectedGlobalStop, m_events);
    EXPECT_EQ(FeatureStatus::Disabled, manager.FindSnapshot("feature_a")->status);
    EXPECT_EQ(FeatureStatus::Disabled, manager.FindSnapshot("feature_b")->status);
}

TEST_F(FeatureManagerTest, ProvidesFeatureContextAndNotifiesStatusChanges)
{
    auto hookService = std::make_shared<DummyHookService>();
    m_services.Register(hookService);

    auto spec = BindSlot(0U, "start_menu", L"StartMenuEnabled", true);
    spec->onStart = [](FeatureContext& ctx) {
        EXPECT_EQ("start_menu", ctx.FeatureId());
        EXPECT_EQ("feature.start_menu", ctx.LogTag());
        EXPECT_EQ(22621U, ctx.Os().build);
        ctx.Services().Require<DummyHookService>().installedGroups += 1;
        ctx.LogInfo("feature '{}' hooked ok", ctx.FeatureId());
    };

    const FeatureRegistration registrations[] = {
        {"start_menu", &CreateSlotFeature<0U>},
    };

    std::vector<FeatureSnapshot> observedHistory;
    FeatureManager manager(m_services, m_config, m_osInfo, [&](std::span<const FeatureSnapshot> snap) {
        ASSERT_EQ(1U, snap.size());
        observedHistory.push_back(snap[0]);
    });

    manager.Register(registrations);
    manager.StartAll();

    EXPECT_EQ(1, hookService->installedGroups);
    ASSERT_EQ(2U, observedHistory.size());
    EXPECT_EQ(FeatureStatus::Starting, observedHistory[0].status);
    EXPECT_EQ(FeatureStatus::Running, observedHistory[1].status);

    // 运行期通过 FeatureContext::ReportStatus 上报降级警告码，触发状态快照更新回调
    ASSERT_NE(nullptr, spec->lastContext);
    spec->lastContext->ReportStatus(FeatureStatus::Running, S_FALSE);

    ASSERT_EQ(3U, observedHistory.size());
    EXPECT_EQ(FeatureStatus::Running, observedHistory[2].status);
    EXPECT_EQ(S_FALSE, observedHistory[2].lastError);
    EXPECT_EQ(S_FALSE, manager.FindSnapshot("start_menu")->lastError);
}

TEST_F(FeatureManagerTest, DegradedStartRemainsActiveUntilDisabledOrStopped)
{
    auto spec = BindSlot(0U, "partial", L"Partial");
    spec->onStart = [](FeatureContext& ctx) { ctx.ReportStatus(FeatureStatus::Degraded, E_NOINTERFACE); };
    const FeatureRegistration registrations[] = {{"partial", &CreateSlotFeature<0U>}};
    FeatureManager manager(m_services, m_config, m_osInfo);
    manager.Register(registrations);
    manager.StartAll();
    EXPECT_TRUE(manager.HasDegradedOrFaultedFeatures());
    EXPECT_FALSE(manager.HasFaultedFeatures());
    manager.StartAll();
    manager.ApplySettings(m_config);
    EXPECT_EQ(1U, spec->startCount);
    EXPECT_EQ(1U, spec->settingsChangedCount);
    EXPECT_EQ(FeatureStatus::Degraded, manager.FindSnapshot("partial")->status);
    EXPECT_EQ(E_NOINTERFACE, manager.FindSnapshot("partial")->lastError);

    ASSERT_EQ(S_OK, m_config.Set(spec->EnabledSetting(), false));
    manager.ApplySettings(m_config);
    EXPECT_EQ(1U, spec->stopCount);
    EXPECT_EQ(FeatureStatus::Disabled, manager.FindSnapshot("partial")->status);
    EXPECT_FALSE(manager.HasDegradedOrFaultedFeatures());

    ASSERT_EQ(S_OK, m_config.Set(spec->EnabledSetting(), true));
    manager.StartAll();
    manager.StopAll();
    manager.StopAll();
    EXPECT_EQ(2U, spec->stopCount);
    EXPECT_EQ(FeatureStatus::Disabled, manager.FindSnapshot("partial")->status);
}

TEST_F(FeatureManagerTest, DegradedFeaturesRetainConflictPriorityAndCanBePreempted)
{
    auto first = BindSlot(0U, "first", L"First", false);
    auto second = BindSlot(1U, "second", L"Second");
    first->SetConflicts({"second"});
    first->onStart = [](FeatureContext& ctx) { ctx.ReportStatus(FeatureStatus::Degraded); };
    const FeatureRegistration registrations[] = {{"first", &CreateSlotFeature<0U>}, {"second", &CreateSlotFeature<1U>}};
    FeatureManager manager(m_services, m_config, m_osInfo);
    manager.Register(registrations);
    manager.StartAll();
    ASSERT_NE(nullptr, second->lastContext);
    second->lastContext->ReportStatus(FeatureStatus::Degraded);
    m_events.clear();
    ASSERT_EQ(S_OK, m_config.Set(first->EnabledSetting(), true));
    manager.ApplySettings(m_config);
    EXPECT_EQ((std::vector<std::string>{"stop:second", "start:first"}), m_events);
    EXPECT_EQ(FeatureStatus::Conflicted, manager.FindSnapshot("second")->status);
    manager.StartAll();
    EXPECT_EQ(1U, first->startCount);
    EXPECT_EQ(1U, second->startCount);

    ASSERT_EQ(S_OK, m_config.Set(first->EnabledSetting(), false));
    manager.StartAll();
    EXPECT_EQ(1U, first->stopCount);
    EXPECT_EQ(2U, second->startCount);
}

TEST_F(FeatureManagerTest, ActiveFaultReportStopsExactlyOnceEvenWhenCleanupReportsAnotherFault)
{
    auto spec = BindSlot(0U, "partial", L"Partial");
    spec->reportFaultOnSettingsChanged = true;
    spec->throwOnSettingsChanged = true;
    spec->reportFaultOnStop = true;
    const FeatureRegistration registrations[] = {{"partial", &CreateSlotFeature<0U>}};
    FeatureManager manager(m_services, m_config, m_osInfo);
    manager.Register(registrations);
    manager.StartAll();
    ASSERT_NE(nullptr, spec->lastContext);
    spec->lastContext->ReportStatus(FeatureStatus::Degraded, S_FALSE);
    EXPECT_TRUE(manager.HasDegradedOrFaultedFeatures());
    spec->lastContext->ReportStatus(FeatureStatus::Running);
    EXPECT_FALSE(manager.HasDegradedOrFaultedFeatures());
    spec->lastContext->ReportStatus(FeatureStatus::Degraded);
    manager.ApplySettings(m_config);
    EXPECT_TRUE(manager.HasFaultedFeatures());
    EXPECT_EQ(E_ACCESSDENIED, manager.FindSnapshot("partial")->lastError);
    spec->lastContext->ReportStatus(FeatureStatus::Running);
    manager.StopAll();
    EXPECT_EQ(FeatureStatus::Faulted, manager.FindSnapshot("partial")->status);
    EXPECT_EQ(1U, spec->stopCount);
}

TEST_F(FeatureManagerTest, IsolatesExceptionThrownDuringOnSettingsChanged)
{
    auto buggy = BindSlot(0U, "buggy_live", L"BuggyLive", true);
    buggy->throwOnSettingsChanged = true;

    auto healthy = BindSlot(1U, "healthy_live", L"HealthyLive", true);

    const FeatureRegistration registrations[] = {
        {"buggy_live", &CreateSlotFeature<0U>},
        {"healthy_live", &CreateSlotFeature<1U>},
    };

    FeatureManager manager(m_services, m_config, m_osInfo);
    manager.Register(registrations);
    manager.StartAll();

    ASSERT_EQ(FeatureStatus::Running, manager.FindSnapshot("buggy_live")->status);
    ASSERT_EQ(FeatureStatus::Running, manager.FindSnapshot("healthy_live")->status);

    manager.ApplySettings(m_config);

    EXPECT_EQ(FeatureStatus::Faulted, manager.FindSnapshot("buggy_live")->status);
    EXPECT_EQ(E_UNEXPECTED, manager.FindSnapshot("buggy_live")->lastError);
    EXPECT_EQ(1U, buggy->stopCount);
    EXPECT_EQ(FeatureStatus::Running, manager.FindSnapshot("healthy_live")->status);
    EXPECT_EQ(1U, healthy->settingsChangedCount);
}

} // namespace
