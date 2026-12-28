#include <gp/base/config/migration.h>
#include <gp/base/core/strings.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/ipc/shared_memory.h>
#include <gp/base/log/ring_buffer.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/protocol.h>
#include <gp/contracts/settings/general.h>
#include <gp/contracts/settings/schema.h>
#include <gp/engine/runtime/runtime.h>
#include <gp/engine/runtime/startup_timing.h>
#include <gp/engine/runtime/unload_scope.h>
#include <gp/version.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <memory>
#include <nlohmann/json.hpp>
#include <objbase.h>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace
{
using namespace gp::engine::runtime;
namespace ipc = gp::contracts::ipc;
namespace ids = gp::contracts::ids;
namespace config = gp::base::config;
namespace fs = std::filesystem;
using gp::base::ipc::NamedEvent;
using gp::base::ipc::WaitResult;
using Mapping = gp::base::ipc::SharedSection<ipc::SharedStateV1>;

constexpr config::Setting<bool> kEnabled{L"Mock", L"Enabled", true};
constexpr config::Setting<uint32_t> kFailures{L"Runtime", L"ConsecutiveFailures", 0U};

struct Probe
{
    std::atomic<bool> degraded{false};
    std::atomic<int> starts{0};
    std::atomic<int> stops{0};
    std::atomic<int> reloads{0};
    std::atomic<DWORD> threadId{0};
    std::vector<int> shutdownOrder;
    std::function<void()> onStop;
};

template <int Id> struct Service
{
    explicit Service(Probe& probe) : m_probe(probe) {}
    ~Service()
    {
        EXPECT_EQ(m_probe.threadId.load(), ::GetCurrentThreadId());
        m_probe.shutdownOrder.push_back(Id);
    }
    Probe& m_probe;
};

class MockFeature final : public IFeature
{
  public:
    const FeatureInfo& Info() const noexcept override
    {
        static constexpr FeatureInfo kInfo{"mock", L"Mock"};
        return kInfo;
    }

    bool IsEnabledInSettings(const config::ConfigStore& store) const override
    {
        return store.Get(kEnabled);
    }

    HRESULT Start(FeatureContext& context) override
    {
        m_context = &context;
        m_probe = &context.Services().Require<Probe>();
        EXPECT_EQ(m_probe->threadId.load(), ::GetCurrentThreadId());
        ++m_probe->starts;
        if (m_probe->degraded.load())
        {
            context.ReportStatus(FeatureStatus::Degraded, E_NOINTERFACE);
        }
        return S_OK;
    }

    void Stop() noexcept override
    {
        if (m_probe)
        {
            EXPECT_EQ(m_probe->threadId.load(), ::GetCurrentThreadId());
            ++m_probe->stops;
            m_probe->shutdownOrder.push_back(0);
            if (m_probe->onStop)
            {
                m_probe->onStop();
            }
        }
    }

    void OnSettingsChanged(const config::ConfigStore&) override
    {
        EXPECT_EQ(m_probe->threadId.load(), ::GetCurrentThreadId());
        ++m_probe->reloads;
        if (m_probe->degraded.load())
        {
            m_context->ReportStatus(FeatureStatus::Degraded, E_NOINTERFACE);
        }
        else
        {
            m_context->ReportStatus(FeatureStatus::Running);
        }
    }

  private:
    Probe* m_probe = nullptr;
    FeatureContext* m_context = nullptr;
};

std::unique_ptr<IFeature> MakeMock()
{
    return std::make_unique<MockFeature>();
}

template <class T> T Load(T& field)
{
    return std::atomic_ref<T>(field).load(std::memory_order_relaxed);
}

// 模拟独立宿主，按契约读取断言所需的字段，不能直接拷贝正在更新的分区。
bool Snapshot(ipc::EngineSection& source, ipc::EngineSection& out)
{
    std::atomic_ref<uint64_t> seq(source.statusSeq);
    for (uint32_t attempt = 0; attempt < ipc::kSeqLockMaxReadRetries; ++attempt)
    {
        const uint64_t before = seq.load(std::memory_order_acquire);
        if (ipc::IsSeqWriteInProgress(before))
        {
            YieldProcessor();
            continue;
        }
        out.statusSeq = before;
        out.status = Load(source.status);
        out.enginePid = Load(source.enginePid);
        for (size_t i = 0; i < 4; ++i)
        {
            out.engineVersion[i] = Load(source.engineVersion[i]);
        }
        out.loadPath = Load(source.loadPath);
        out.safeModeReason = Load(source.safeModeReason);
        out.commandAckSeq = Load(source.commandAckSeq);
        out.featureCount = Load(source.featureCount);
        out.lastError = Load(source.lastError);
        for (size_t i = 0; i < 2; ++i)
        {
            out.features[i].status = Load(source.features[i].status);
            out.features[i].lastError = Load(source.features[i].lastError);
            for (size_t j = 0; j < ipc::kFeatureIdCapacity; ++j)
            {
                out.features[i].id[j] = Load(source.features[i].id[j]);
            }
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (ipc::IsSeqSnapshotConsistent(before, seq.load(std::memory_order_relaxed)))
        {
            return true;
        }
    }
    return false;
}

class RuntimeTest : public testing::Test
{
  protected:
    std::wstring Name(std::wstring_view name) const
    {
        return L"Local\\" + m_options.testEnvironment->namePrefix + std::wstring(name.substr(6));
    }

    void SetUp() override
    {
        GUID guid{};
        ASSERT_EQ(S_OK, ::CoCreateGuid(&guid));
        const auto id = gp::base::core::FormatGuid(guid);
        ASSERT_FALSE(id.empty());
        auto& test = m_options.testEnvironment.emplace();
        test.namePrefix = id + L".";
        test.registryRoot = L"Software\\GlassPill.Test\\" + id;
        test.dataRoot = (fs::temp_directory_path() / id).wstring();
        test.os.build = ids::kMinimumBuild;
        m_config = config::ConfigStore(config::CreateRegistryBackend(HKEY_CURRENT_USER, test.registryRoot));
        ASSERT_NE(nullptr, m_config.Backend());
        auto mapping =
            Mapping::CreateOrOpen(Name(ids::kSharedStateName), ipc::kSharedStateMagic, ipc::kSharedStateVersion);
        ASSERT_TRUE(mapping.Ok());
        m_mapping = std::move(mapping).Value();
        auto status = NamedEvent::Create(Name(ids::kEngineStatusEvent));
        auto command = NamedEvent::Create(Name(ids::kEngineCommandEvent));
        ASSERT_TRUE(status.Ok());
        ASSERT_TRUE(command.Ok());
        m_status = std::move(status).Value();
        m_command = std::move(command).Value();

        m_options.module = ::GetModuleHandleW(nullptr);
        m_options.features = m_features;
        m_options.registerServices = [probe = m_probe](ServiceRegistry& services, EngineThread& thread) {
            EXPECT_TRUE(thread.IsCurrentThread());
            probe->threadId = ::GetCurrentThreadId();
            services.Register(probe);
            services.Register(std::make_shared<Service<1>>(*probe));
            services.Register(std::make_shared<Service<2>>(*probe));
        };
    }

    void TearDown() override
    {
        m_runtime.Shutdown(ShutdownReason::Normal);
        EXPECT_EQ(EngineStatus::NotLoaded, m_runtime.Status());
        if (m_options.testEnvironment)
        {
            const auto& test = *m_options.testEnvironment;
            if (!test.registryRoot.empty())
            {
                const LSTATUS result = ::RegDeleteTreeW(HKEY_CURRENT_USER, test.registryRoot.c_str());
                EXPECT_TRUE(result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND);
            }
            if (!test.dataRoot.empty())
            {
                std::error_code ec;
                fs::remove_all(test.dataRoot, ec);
                EXPECT_FALSE(ec);
            }
        }
    }

    template <class Predicate> bool WaitFor(Predicate predicate)
    {
        const auto deadline = ::GetTickCount64() + 5000ULL;
        for (;;)
        {
            if (Snapshot(m_mapping.Get()->engine, m_state) && predicate())
            {
                return true;
            }
            const auto now = ::GetTickCount64();
            if (now >= deadline || m_status.Wait(static_cast<DWORD>(deadline - now)) != WaitResult::Signaled)
            {
                return false;
            }
        }
    }

    bool Start(EngineStatus expected = EngineStatus::Running)
    {
        return m_runtime.Initialize(m_options) == S_OK && WaitFor([&] { return m_state.status == expected; });
    }

    uint64_t Request(ipc::HostCommand command)
    {
        auto& host = m_mapping.Get()->host;
        const std::atomic_ref<uint64_t> seq(host.commandSeq);
        const auto next = seq.fetch_add(1, std::memory_order_acq_rel) + ipc::kSeqLockPublishIncrement;
        std::atomic_ref<ipc::HostCommand>(host.command).store(command, std::memory_order_relaxed);
        seq.store(next, std::memory_order_release);
        return m_command.Set() == S_OK ? next : 0;
    }

    bool Send(ipc::HostCommand command)
    {
        const auto next = Request(command);
        return next && WaitFor([&] { return m_state.commandAckSeq == next; });
    }

    void ExpectInstanceReleased() const
    {
        const auto name = Name(std::format(ids::kEngineInstanceMutexFormat, ::GetCurrentProcessId()));
        auto mutex = gp::base::ipc::NamedMutex::Create(name);
        ASSERT_TRUE(mutex.Ok());
        EXPECT_FALSE(mutex.Value().AlreadyExisted());
    }

    Runtime& m_runtime = Runtime::Instance();
    RuntimeOptions m_options;
    std::array<FeatureRegistration, 1> m_features{{{"mock", MakeMock}}};
    std::shared_ptr<Probe> m_probe = std::make_shared<Probe>();
    config::ConfigStore m_config{nullptr};
    Mapping m_mapping;
    NamedEvent m_status;
    NamedEvent m_command;
    ipc::EngineSection m_state{};
};

TEST_F(RuntimeTest, StartupTimingBuffersEntryAndHookAndLogsEachOnce)
{
    MarkStartup(StartupEvent::DllMain, 100);
    MarkStartup(StartupEvent::SsoFactory, 110);
    MarkStartup(StartupEvent::SsoFactory, 115);
    MarkStartup(StartupEvent::SsoOpen, 120);
    ASSERT_TRUE(Start());
    const auto count = [](std::string_view fragment) {
        const auto lines = gp::base::log::SnapshotRecent();
        return std::ranges::count_if(lines, [&](const auto& line) {
            return line.find("[INFO ") != std::string::npos && line.find("[boot] pid=") != std::string::npos &&
                   line.find(fragment) != std::string::npos;
        });
    };
    EXPECT_EQ(1, count("run=100 event=DllMain qpc=100 hz="));
    EXPECT_EQ(1, count("run=100 event=SsoFactory qpc=110 hz="));
    EXPECT_EQ(1, count("run=100 event=SsoOpen qpc=120 hz="));
    EXPECT_EQ(1, count("run=100 event=Initialize qpc="));
    MarkStartup(StartupEvent::HookAttach, 160);
    EXPECT_EQ(0, count("event=HookAttach"));
    FlushStartupTiming();
    MarkStartup(StartupEvent::HookAttach, 180);
    FlushStartupTiming();
    EXPECT_EQ(1, count("event=HookAttach"));
    EXPECT_EQ(1, count("event=HookAttach qpc=160 hz="));
    MarkStartup(StartupEvent::BackgroundWrite, 190);
    BeginReinstallTiming();
    MarkStartup(StartupEvent::BackgroundWrite, 210);
    FlushStartupTiming();
    EXPECT_EQ(1, count("event=Reinstall qpc="));
    EXPECT_EQ(1, count("event=DllMain qpc="));
    EXPECT_EQ(1, count("event=BackgroundWrite qpc=210 hz="));
    EXPECT_EQ(0, count("run=100 event=BackgroundWrite qpc=210 hz="));
}

TEST_F(RuntimeTest, PublishesVersionAndFeaturesAndShutsDownInReverseOrder)
{
    m_mapping.Get()->host.hostPid = 1234;
    m_mapping.Get()->engine.statusSeq = 5;
    ASSERT_TRUE(Start());
    EXPECT_EQ(EngineStatus::Running, m_runtime.Status());
    EXPECT_GT(m_state.statusSeq, 5ULL);
    EXPECT_FALSE(ipc::IsSeqWriteInProgress(m_state.statusSeq));
    EXPECT_EQ(::GetCurrentProcessId(), m_state.enginePid);
    EXPECT_EQ(static_cast<uint32_t>(GP_VERSION_MAJOR), m_state.engineVersion[0]);
    EXPECT_EQ(static_cast<uint32_t>(GP_VERSION_MINOR), m_state.engineVersion[1]);
    EXPECT_EQ(static_cast<uint32_t>(GP_VERSION_PATCH), m_state.engineVersion[2]);
    EXPECT_EQ(static_cast<uint32_t>(GP_VERSION_BUILD), m_state.engineVersion[3]);
    EXPECT_EQ(ipc::kLoadPathShellServiceObject, m_state.loadPath);
    EXPECT_EQ(ipc::SafeModeReason::None, m_state.safeModeReason);
    EXPECT_EQ(0ULL, m_state.commandAckSeq);
    EXPECT_EQ(S_OK, m_state.lastError);
    ASSERT_EQ(1U, m_state.featureCount);
    EXPECT_STREQ("mock", m_state.features[0].id);
    EXPECT_EQ(FeatureStatus::Running, m_state.features[0].status);
    EXPECT_EQ(S_OK, m_state.features[0].lastError);
    EXPECT_EQ(gp::contracts::settings::kSchemaVersion, m_config.Get(config::kSchemaVersionSetting));
    EXPECT_EQ(1U, m_config.Get(kFailures));

    m_options.loadPath = LoadPath::Injected;
    EXPECT_EQ(S_FALSE, m_runtime.Initialize(m_options));
    EXPECT_EQ(1, m_probe->starts.load());
    m_runtime.Shutdown(ShutdownReason::Normal);
    ASSERT_TRUE(Snapshot(m_mapping.Get()->engine, m_state));
    EXPECT_EQ(EngineStatus::NotLoaded, m_state.status);
    EXPECT_EQ(FeatureStatus::Disabled, m_state.features[0].status);
    EXPECT_EQ(1234U, m_mapping.Get()->host.hostPid);
    EXPECT_EQ(0U, m_config.Get(kFailures));
    EXPECT_EQ((std::vector<int>{0, 2, 1}), m_probe->shutdownOrder);
    EXPECT_TRUE(fs::exists(fs::path(m_options.testEnvironment->dataRoot) / L"logs" / L"engine.log"));
}

TEST_F(RuntimeTest, ExistingProcessMutexRejectsDuplicateBeforeStartingServices)
{
    auto mutex =
        gp::base::ipc::NamedMutex::Create(Name(std::format(ids::kEngineInstanceMutexFormat, ::GetCurrentProcessId())));
    ASSERT_TRUE(mutex.Ok());
    EXPECT_EQ(S_FALSE, m_runtime.Initialize(m_options));
    EXPECT_EQ(EngineStatus::NotLoaded, m_runtime.Status());
    EXPECT_EQ(0U, m_probe->threadId.load());
}

TEST_F(RuntimeTest, RegistryChangesToggleIndividualAndGlobalSettings)
{
    ASSERT_TRUE(Start());
    ASSERT_EQ(S_OK, m_config.Set(kEnabled, false));
    ASSERT_TRUE(WaitFor([&] { return m_state.features[0].status == FeatureStatus::Disabled; }));
    EXPECT_EQ(1, m_probe->stops.load());
    ASSERT_EQ(S_OK, m_config.Set(kEnabled, true));
    ASSERT_TRUE(WaitFor([&] { return m_state.features[0].status == FeatureStatus::Running; }));
    EXPECT_EQ(2, m_probe->starts.load());
    ASSERT_EQ(S_OK, m_config.Set(gp::contracts::settings::general::kEnabled, false));
    ASSERT_TRUE(WaitFor([&] { return m_state.features[0].status == FeatureStatus::Disabled; }));
    EXPECT_EQ(2, m_probe->stops.load());
}

TEST_F(RuntimeTest, AcknowledgesCommandsAfterExecutionAndKeepsSafeModeLatched)
{
    ASSERT_TRUE(Start());
    ASSERT_TRUE(Send(ipc::HostCommand::ReloadSettings));
    EXPECT_EQ(1, m_probe->reloads.load());
    ASSERT_TRUE(Send(ipc::HostCommand::StopAllFeatures));
    EXPECT_EQ(FeatureStatus::Disabled, m_state.features[0].status);
    ASSERT_TRUE(Send(ipc::HostCommand::StartAllFeatures));
    EXPECT_EQ(FeatureStatus::Running, m_state.features[0].status);
    EXPECT_EQ(2, m_probe->starts.load());
    ASSERT_TRUE(Send(ipc::HostCommand::EnterSafeMode));
    EXPECT_EQ(EngineStatus::SafeMode, m_runtime.Status());
    EXPECT_EQ(ipc::SafeModeReason::HostCommanded, m_state.safeModeReason);
    EXPECT_EQ(FeatureStatus::Disabled, m_state.features[0].status);
    ASSERT_TRUE(Send(ipc::HostCommand::StartAllFeatures));
    EXPECT_EQ(E_ACCESSDENIED, m_state.lastError);
    ASSERT_TRUE(Send(ipc::HostCommand::DumpDiagnostics));
    EXPECT_EQ(12ULL, m_state.commandAckSeq);
    ASSERT_EQ(S_OK, m_state.lastError);
    {
        std::ifstream file(fs::path(m_options.testEnvironment->dataRoot) / L"logs" / ipc::kDiagnosticsSnapshot);
        ASSERT_TRUE(file);
        const auto data = nlohmann::json::parse(file);
        EXPECT_EQ(m_state.commandAckSeq, data.at("commandSeq").get<uint64_t>());
        EXPECT_EQ(::GetCurrentProcessId(), data.at("enginePid").get<DWORD>());
        EXPECT_TRUE(data.at("modules").is_array());
        ASSERT_FALSE(data.at("modules").empty());
        EXPECT_TRUE(data.at("modules").front().contains("version"));
    }
    EXPECT_EQ(EngineStatus::SafeMode, m_state.status);
    EXPECT_EQ(2, m_probe->starts.load());
    ASSERT_TRUE(Send(ipc::HostCommand::UnloadEngine));
    EXPECT_EQ(EngineStatus::NotLoaded, m_state.status);
    EXPECT_EQ(0U, m_config.Get(kFailures));
}

TEST_F(RuntimeTest, UnloadAcknowledgementFollowsLastRestore)
{
    auto posted = std::make_shared<std::promise<std::function<void()>>>();
    auto ready = posted->get_future();
    m_probe->onStop = [posted] {
        std::function<void()> task = [] {};
        UnloadScope::Track(task);
        posted->set_value(std::move(task));
    };
    ASSERT_TRUE(Start());
    const auto seq = Request(ipc::HostCommand::UnloadEngine);
    ASSERT_NE(0ULL, seq);
    ASSERT_EQ(std::future_status::ready, ready.wait_for(std::chrono::seconds(3)));
    auto restore = ready.get();
    ASSERT_TRUE(WaitFor([&] { return m_state.features[0].status == FeatureStatus::Disabled; }));
    EXPECT_EQ(EngineStatus::Stopping, m_state.status);
    EXPECT_FALSE(m_runtime.CanRestartAfterUnload());
    EXPECT_NE(seq, m_state.commandAckSeq);
    restore();
    ASSERT_TRUE(WaitFor([&] { return m_state.commandAckSeq == seq; }));
    EXPECT_EQ(EngineStatus::NotLoaded, m_state.status);
    EXPECT_EQ(S_OK, m_state.lastError);
}

TEST_F(RuntimeTest, LostRestoreFailsUnloadEvenWhenFeatureStopReturned)
{
    m_probe->onStop = [] {
        std::function<void()> dropped = [] {};
        UnloadScope::Track(dropped);
    };
    ASSERT_TRUE(Start());
    ASSERT_TRUE(Send(ipc::HostCommand::UnloadEngine));
    EXPECT_EQ(EngineStatus::Faulted, m_state.status);
    EXPECT_EQ(RO_E_CLOSED, m_state.lastError);
    EXPECT_FALSE(m_runtime.CanRestartAfterUnload());
}

TEST_F(RuntimeTest, LateRestoreCannotReplaceTimeoutAcknowledgement)
{
    auto posted = std::make_shared<std::promise<std::function<void()>>>();
    auto ready = posted->get_future();
    m_probe->onStop = [posted] {
        std::function<void()> task = [] {};
        UnloadScope::Track(task);
        posted->set_value(std::move(task));
    };
    ASSERT_TRUE(Start());
    ASSERT_TRUE(Send(ipc::HostCommand::UnloadEngine));
    EXPECT_EQ(EngineStatus::Faulted, m_state.status);
    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_TIMEOUT), m_state.lastError);
    const auto version = m_state.statusSeq;
    m_runtime.Shutdown(ShutdownReason::Normal);
    ASSERT_EQ(std::future_status::ready, ready.wait_for(std::chrono::seconds(0)));
    ready.get()();
    ASSERT_TRUE(Snapshot(m_mapping.Get()->engine, m_state));
    EXPECT_EQ(version, m_state.statusSeq);
}

TEST_F(RuntimeTest, CrashLoopDoesNotRegisterServicesOrClearEvidence)
{
    ASSERT_EQ(S_OK, m_config.Set(kFailures, 3U));
    ASSERT_TRUE(Start(EngineStatus::SafeMode));
    EXPECT_EQ(ipc::SafeModeReason::CrashLoop, m_state.safeModeReason);
    EXPECT_EQ(0U, m_state.featureCount);
    EXPECT_EQ(0U, m_probe->threadId.load());
    EXPECT_EQ(0, m_probe->starts.load());
    m_runtime.Shutdown(ShutdownReason::Normal);
    EXPECT_EQ(3U, m_config.Get(kFailures));
}

TEST_F(RuntimeTest, ThreeAbnormalStartsLatchUntilExplicitExitAndRearmProtection)
{
    for (uint32_t i = 1; i <= 3; ++i)
    {
        ASSERT_TRUE(Start());
        m_runtime.Shutdown(ShutdownReason::Abnormal);
        ASSERT_EQ(i, m_config.Get(kFailures));
    }
    ASSERT_TRUE(Start(EngineStatus::SafeMode));
    EXPECT_EQ(ipc::SafeModeReason::CrashLoop, m_state.safeModeReason);
    EXPECT_EQ(3, m_probe->starts.load());
    ASSERT_EQ(S_OK, m_config.Set(kFailures, 0U));
    ASSERT_TRUE(Send(ipc::HostCommand::StartAllFeatures));
    EXPECT_EQ(E_ACCESSDENIED, m_state.lastError);
    ASSERT_EQ(S_OK, m_config.Set(gp::contracts::settings::general::kSafeModeExitRequest, 1U));
    ASSERT_TRUE(WaitFor([&] { return m_state.status == EngineStatus::Running; }));
    EXPECT_EQ(ipc::SafeModeReason::None, m_state.safeModeReason);
    EXPECT_EQ(1U, m_config.Get(kFailures));
    EXPECT_EQ(4, m_probe->starts.load());
    ASSERT_TRUE(Send(ipc::HostCommand::UnloadEngine));
    EXPECT_EQ(FeatureStatus::Disabled, m_state.features[0].status);
    EXPECT_EQ(0U, m_config.Get(kFailures));
}

TEST_F(RuntimeTest, ShiftAndHostSafeModeRequireFreshExitAndRespectGlobalSwitch)
{
    namespace general = gp::contracts::settings::general;
    m_options.testEnvironment->shiftDown = true;
    ASSERT_EQ(S_OK, m_config.Set(general::kSafeModeExitRequest, 7U));
    ASSERT_TRUE(Start(EngineStatus::SafeMode));
    EXPECT_EQ(ipc::SafeModeReason::ShiftKey, m_state.safeModeReason);
    ASSERT_EQ(S_OK, m_config.Set(general::kEnabled, false));
    ASSERT_EQ(S_OK, m_config.Set(general::kSafeModeExitRequest, 8U));
    ASSERT_TRUE(WaitFor([&] { return m_state.status == EngineStatus::Running; }));
    EXPECT_EQ(0, m_probe->starts.load());
    ASSERT_TRUE(Send(ipc::HostCommand::EnterSafeMode));
    ASSERT_EQ(S_OK, m_config.Set(general::kEnabled, true));
    ASSERT_EQ(S_OK, m_config.Set(general::kForceSafeMode, true));
    ASSERT_EQ(S_OK, m_config.Set(general::kSafeModeExitRequest, 9U));
    ASSERT_TRUE(WaitFor([&] { return m_state.safeModeReason == ipc::SafeModeReason::UserForced; }));
    EXPECT_EQ(0, m_probe->starts.load());
    ASSERT_EQ(S_OK, m_config.Set(general::kForceSafeMode, false));
    ASSERT_EQ(S_OK, m_config.Set(general::kSafeModeExitRequest, 10U));
    ASSERT_TRUE(WaitFor([&] { return m_state.status == EngineStatus::Running; }));
    EXPECT_EQ(1, m_probe->starts.load());
}

TEST_F(RuntimeTest, RestartPreservesAckAndRejectsReplay)
{
    ASSERT_TRUE(Start());
    ASSERT_TRUE(Send(ipc::HostCommand::ReloadSettings));
    m_runtime.Shutdown(ShutdownReason::Abnormal);
    EXPECT_EQ(1U, m_config.Get(kFailures));

    ASSERT_EQ(S_OK, m_command.Set());
    ASSERT_TRUE(Start());
    EXPECT_EQ(2ULL, m_state.commandAckSeq);
    EXPECT_EQ(2U, m_config.Get(kFailures));
    ASSERT_TRUE(Send(ipc::HostCommand::DumpDiagnostics));
    EXPECT_EQ(4ULL, m_state.commandAckSeq);
    EXPECT_EQ(1, m_probe->reloads.load());
}

TEST_F(RuntimeTest, UnsupportedBuildSkipsServiceRegistration)
{
    m_options.testEnvironment->os.build = ids::kMinimumBuild - 1U;
    ASSERT_TRUE(Start(EngineStatus::SafeMode));
    EXPECT_EQ(ipc::SafeModeReason::UnsupportedBuild, m_state.safeModeReason);
    EXPECT_EQ(0U, m_probe->threadId.load());
    EXPECT_EQ(0U, m_config.Get(kFailures));
}

TEST_F(RuntimeTest, ReportsFaultedFeatureAndRetainsHealthyFeature)
{
    const FeatureRegistration features[] = {{"mock", MakeMock}, {"broken", nullptr}};
    m_options.features = features;
    m_options.loadPath = LoadPath::Injected;
    ASSERT_TRUE(Start(EngineStatus::Degraded));
    ASSERT_EQ(2U, m_state.featureCount);
    EXPECT_EQ(ipc::kLoadPathInjected, m_state.loadPath);
    EXPECT_EQ(FeatureStatus::Running, m_state.features[0].status);
    EXPECT_EQ(FeatureStatus::Faulted, m_state.features[1].status);
    EXPECT_EQ(E_POINTER, m_state.features[1].lastError);
}

TEST_F(RuntimeTest, DegradedStartReceivesUpdatesAndCanRecoverOrBeDisabled)
{
    m_probe->degraded = true;
    ASSERT_TRUE(Start(EngineStatus::Degraded));
    EXPECT_EQ(EngineStatus::Degraded, m_runtime.Status());
    EXPECT_EQ(FeatureStatus::Degraded, m_state.features[0].status);
    EXPECT_EQ(E_NOINTERFACE, m_state.features[0].lastError);
    m_probe->degraded = false;
    ASSERT_TRUE(Send(ipc::HostCommand::ReloadSettings));
    EXPECT_EQ(EngineStatus::Running, m_state.status);
    EXPECT_EQ(FeatureStatus::Running, m_state.features[0].status);
    EXPECT_EQ(S_OK, m_state.features[0].lastError);
    m_probe->degraded = true;
    ASSERT_TRUE(Send(ipc::HostCommand::ReloadSettings));
    EXPECT_EQ(EngineStatus::Degraded, m_state.status);
    EXPECT_EQ(FeatureStatus::Degraded, m_state.features[0].status);
    EXPECT_EQ(2, m_probe->reloads.load());
    EXPECT_EQ(1, m_probe->starts.load());
    ASSERT_EQ(S_OK, m_config.Set(kEnabled, false));
    ASSERT_TRUE(WaitFor([&] { return m_state.features[0].status == FeatureStatus::Disabled; }));
    EXPECT_EQ(EngineStatus::Running, m_state.status);
    EXPECT_EQ(1, m_probe->stops.load());
}

TEST_F(RuntimeTest, SameModuleCanReactivateOnlyAfterIndependentUnload)
{
    EXPECT_FALSE(m_runtime.CanRestartAfterUnload());
    m_options.loadPath = LoadPath::Injected;
    for (int cycle = 1; cycle <= 3; ++cycle)
    {
        ASSERT_TRUE(Start());
        EXPECT_FALSE(m_runtime.CanRestartAfterUnload());
        EXPECT_EQ(cycle, m_probe->starts.load());
        ASSERT_TRUE(Send(ipc::HostCommand::UnloadEngine));
        ASSERT_EQ(EngineStatus::NotLoaded, m_state.status);
        // 生产宿主通过 IPC 停用旧会话，不会再额外调用进程内的 Shutdown。
        const auto deadline = ::GetTickCount64() + 3000;
        while (!m_runtime.CanRestartAfterUnload() && ::GetTickCount64() < deadline)
        {
            ::Sleep(1);
        }
        ASSERT_TRUE(m_runtime.CanRestartAfterUnload());
        ExpectInstanceReleased();
    }
    ASSERT_TRUE(Start());
    ASSERT_TRUE(Send(ipc::HostCommand::UnloadForUpgrade));
    EXPECT_EQ(EngineStatus::NotLoaded, m_state.status);
    EXPECT_FALSE(m_runtime.CanRestartAfterUnload());
}

TEST_F(RuntimeTest, DegradedUnloadReleasesInstanceBeforeRestart)
{
    m_probe->degraded = true;
    for (int cycle = 1; cycle <= 3; ++cycle)
    {
        ASSERT_TRUE(Start(EngineStatus::Degraded));
        ASSERT_TRUE(Send(ipc::HostCommand::UnloadEngine));
        EXPECT_EQ(FeatureStatus::Disabled, m_state.features[0].status);
        EXPECT_EQ(EngineStatus::NotLoaded, m_state.status);
        m_runtime.Shutdown(ShutdownReason::Normal);
        EXPECT_EQ(cycle, m_probe->stops.load());
        ExpectInstanceReleased();
    }
}

TEST_F(RuntimeTest, UnexpectedMessageLoopExitDrainsCallbacksAndAllowsRestart)
{
    ASSERT_TRUE(Start());
    // 绕过正常 Shutdown，让消息循环先退出。仍须在原 STA 上逆序撤销活跃功能和服务。
    ASSERT_TRUE(::PostThreadMessageW(m_probe->threadId.load(), WM_QUIT, 0, 0));
    ASSERT_TRUE(WaitFor([&] { return m_state.status == EngineStatus::NotLoaded; }));
    m_runtime.Shutdown(ShutdownReason::Normal);
    ExpectInstanceReleased();
    EXPECT_EQ((std::vector<int>{0, 2, 1}), m_probe->shutdownOrder);
    EXPECT_EQ(1U, m_config.Get(kFailures));
    ASSERT_TRUE(Start());
    ASSERT_TRUE(Send(ipc::HostCommand::ReloadSettings));
    EXPECT_EQ(1, m_probe->reloads.load());
    m_runtime.Shutdown(ShutdownReason::Normal);
    ExpectInstanceReleased();
    EXPECT_EQ(0U, m_config.Get(kFailures));
}

TEST_F(RuntimeTest, FailedRegistrationRollsBackAndRetainsCrashCount)
{
    m_options.registerServices = [probe = m_probe](ServiceRegistry& services, EngineThread&) {
        probe->threadId = ::GetCurrentThreadId();
        services.Register(std::make_shared<Service<1>>(*probe));
        throw std::runtime_error("registration failure");
    };
    ASSERT_TRUE(Start(EngineStatus::Faulted));
    EXPECT_EQ(E_UNEXPECTED, m_state.lastError);
    m_runtime.Shutdown(ShutdownReason::Normal);
    ExpectInstanceReleased();
    EXPECT_EQ(1U, m_config.Get(kFailures));
    EXPECT_EQ((std::vector<int>{1}), m_probe->shutdownOrder);
}
} // namespace
