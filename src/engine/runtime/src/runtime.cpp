#include <gp/base/config/migration.h>
#include <gp/base/config/watcher.h>
#include <gp/base/core/error.h>
#include <gp/base/log/log.h>
#include <gp/base/os/paths.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/settings/general.h>
#include <gp/contracts/settings/schema.h>
#include <gp/engine/runtime/coalescer.h>
#include <gp/engine/runtime/runtime.h>
#include <gp/engine/runtime/startup_timing.h>
#include <gp/engine/runtime/unload_scope.h>
#include <gp/engine/safety/crash_guard.h>
#include <gp/engine/safety/exception_recorder.h>
#include <gp/engine/safety/guarded_call.h>
#include <gp/engine/safety/safe_mode.h>

#include "diagnostics.h"
#include "runtime_ipc.h"

#include <wil/resource.h>
#include <wil/result.h>

#include <algorithm>
#include <atomic>
#include <utility>
#include <vector>

namespace gp::engine::runtime
{
namespace
{
using contracts::ipc::HostCommand;
using contracts::ipc::SafeModeReason;
constexpr DWORD kShutdownTimeoutMs = 3000;
constexpr DWORD kUnloadTimeoutMs = 1500;
constexpr DWORD kSettingsWindowMs = 50;
} // namespace

// 每轮启动独立持有所有回调上下文，退出通知完成之前不允许新一轮启动复用资源。
struct Runtime::Session : std::enable_shared_from_this<Session>
{
    explicit Session(const RuntimeOptions& source) : options(source)
    {
        ids.reserve(source.features.size());
        registrations.reserve(source.features.size());
        for (auto registration : source.features)
        {
            registration.id = ids.emplace_back(registration.id);
            registrations.push_back(registration);
        }
        options.features = registrations;
    }

    ~Session() noexcept
    {
        if (exitWait)
        {
            ::SetThreadpoolWait(exitWait, nullptr, nullptr);
            ::WaitForThreadpoolWaitCallbacks(exitWait, TRUE);
            ::CloseThreadpoolWait(exitWait);
        }
        // 启动中断可能取消尚未运行的 OnExit，排空回调后才能兜底释放互斥体。
        ipc.ReleaseInstance();
    }

    std::vector<std::string> ids;
    std::vector<FeatureRegistration> registrations;
    RuntimeOptions options;
    EngineThread thread;
    RuntimeIpc ipc;
    std::atomic<EngineStatus> status{EngineStatus::Starting};
    wil::unique_handle done{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    wil::unique_handle worker;
    PTP_WAIT exitWait = nullptr;
    HRESULT admission = E_PENDING;

    base::config::ConfigStore config{nullptr};
    std::optional<safety::CrashGuard> guard;
    bool armed = false;
    bool recorder = false;
    ServiceRegistry services;
    std::unique_ptr<FeatureManager> manager;
    std::optional<Coalescer> changes;
    base::config::ConfigWatcher watcher;
    std::mutex waitMutex;
    PTP_WAIT commandWait = nullptr;
    bool finishing = false;
    bool independentUnload = false;
    uint64_t pendingUnload = 0;
    bool paused = false;
    uint32_t exitRequest = 0;
    base::os::OsInfo systemInfo{};
    std::wstring logDirectory;
    std::wstring crashDirectory;
    HRESULT ipcError = S_OK;

    [[nodiscard]] bool Done() const noexcept
    {
        return ::WaitForSingleObject(done.get(), 0) == WAIT_OBJECT_0;
    }

    std::wstring_view Prefix() const noexcept
    {
        return options.testEnvironment ? std::wstring_view(options.testEnvironment->namePrefix) : std::wstring_view{};
    }

    // 从宿主命令发起关闭时，STA 不能等待自己。线程句柄有信号后再关闭日志并释放单实例。
    static void CALLBACK OnExit(PTP_CALLBACK_INSTANCE instance, void* context, PTP_WAIT, TP_WAIT_RESULT) noexcept
    {
        // 仅借用上下文，不能在等待回调中释放 Session 的最后一个引用并等待自身。
        auto& self = *static_cast<Session*>(context);
        base::log::ShutdownLogging();
        self.ipc.ReleaseInstance();
        ::SetEventWhenCallbackReturns(instance, self.done.get());
    }

    HRESULT Admit()
    {
        const HRESULT hr = ipc.AcquireInstance(Prefix());
        if (hr != S_OK)
        {
            return hr;
        }
        worker.reset(::OpenThread(SYNCHRONIZE, FALSE, ::GetCurrentThreadId()));
        if (!worker)
        {
            return base::core::HResultFromLastError();
        }
        exitWait = ::CreateThreadpoolWait(OnExit, this, nullptr);
        if (!exitWait)
        {
            return base::core::HResultFromLastError();
        }
        ::SetThreadpoolWait(exitWait, worker.get(), nullptr);
        return S_OK;
    }

    void Publish(EngineStatus next) noexcept
    {
        ipc.state.status = next;
        status.store(next);
        ipc.Publish();
    }

    void SetError(HRESULT hr, std::string_view source) noexcept
    {
        ipc.state.lastError = hr;
        auto& buffer = ipc.state.lastErrorSource;
        std::fill_n(buffer, sizeof(buffer), '\0');
        if (!source.empty())
        {
            std::copy_n(source.data(), std::min(source.size(), sizeof(buffer) - 1), buffer);
        }
    }

    EngineStatus Health() const noexcept
    {
        return FAILED(ipcError) || (manager && manager->HasDegradedOrFaultedFeatures()) ? EngineStatus::Degraded
                                                                                        : EngineStatus::Running;
    }

    void OnFeatures(std::span<const FeatureSnapshot> features) noexcept
    {
        ipc.UpdateFeatures(features);
        const auto current = ipc.state.status;
        Publish(current == EngineStatus::Running || current == EngineStatus::Degraded ? Health() : current);
    }

    void Reload() noexcept
    {
        if (!finishing && !paused && manager && ipc.state.status != EngineStatus::SafeMode)
        {
            manager->ApplySettings(config);
        }
    }

    void DumpDiagnostics() const noexcept
    {
        const auto& state = ipc.state;
        GP_LOG_INFO("runtime", "diagnostics: pid={} status={} safeMode={} features={} ack={}", state.enginePid,
                    static_cast<uint32_t>(state.status), static_cast<uint32_t>(state.safeModeReason),
                    state.featureCount, state.commandAckSeq);
        for (uint32_t i = 0; i < state.featureCount; ++i)
        {
            const auto& slot = state.features[i];
            GP_LOG_INFO("runtime", "feature '{}': status={} hr=0x{:08X}", std::string_view(slot.id),
                        static_cast<uint32_t>(slot.status), static_cast<uint32_t>(slot.lastError));
        }
    }

    HRESULT Execute(HostCommand command, uint64_t seq) noexcept
    {
        switch (command)
        {
        case HostCommand::ReloadSettings:
            Reload();
            break;
        case HostCommand::StopAllFeatures:
            // 在明确收到启动命令前，注册表通知不能意外重启已暂停的功能。
            paused = true;
            if (manager)
            {
                manager->StopAll();
            }
            break;
        case HostCommand::StartAllFeatures:
            if (!manager || ipc.state.status == EngineStatus::SafeMode)
            {
                return E_ACCESSDENIED;
            }
            paused = false;
            manager->StartAll();
            break;
        case HostCommand::EnterSafeMode:
            paused = true;
            if (manager)
            {
                manager->StopAll();
            }
            if (ipc.state.status != EngineStatus::SafeMode)
            {
                exitRequest = config.Get(contracts::settings::general::kSafeModeExitRequest);
                ipc.state.safeModeReason = SafeModeReason::HostCommanded;
                ipc.state.status = EngineStatus::SafeMode;
            }
            break;
        case HostCommand::DumpDiagnostics:
            DumpDiagnostics();
            return WriteDiagnostics(logDirectory, seq, ipc.state, services, options);
        default:
            return E_INVALIDARG;
        }
        return S_OK;
    }

    void HandleCommand(HostCommand command, uint64_t seq) noexcept
    {
        if (!commandWait)
        {
            return;
        }
        // 仅由 STA 重新开始等待，避免与关闭操作竞争。期间新来的信号由自动复位事件保留。
        ::SetThreadpoolWait(commandWait, ipc.CommandEvent(), nullptr);
        if (seq <= ipc.state.commandAckSeq)
        {
            return;
        }
        if (command == HostCommand::UnloadEngine || command == HostCommand::UnloadForUpgrade)
        {
            Finish(ShutdownReason::Unload, S_OK, seq, command == HostCommand::UnloadForUpgrade);
            return;
        }
        const HRESULT hr = safety::GuardedCall("runtime.command", [&] { return Execute(command, seq); });
        SetError(hr, FAILED(hr) ? "command" : "");
        ipc.state.commandAckSeq = seq;
        Publish(ipc.state.status);
    }

    static void CALLBACK OnCommand(PTP_CALLBACK_INSTANCE, void* context, PTP_WAIT, TP_WAIT_RESULT) noexcept
    {
        auto& self = *static_cast<Session*>(context);
        const HRESULT hr = safety::GuardedCall("runtime.command.wait", [&] {
            HostCommand command = HostCommand::None;
            uint64_t seq = 0;
            if (!self.ipc.ReadCommand(command, seq))
            {
                GP_LOG_WARN("runtime", "command snapshot unstable: ignoring notification");
            }
            return self.thread.Post([&self, command, seq] { self.HandleCommand(command, seq); });
        });
        if (FAILED(hr))
        {
            GP_LOG_WARN("runtime", "command dispatch failed: hr=0x{:08X}", static_cast<uint32_t>(hr));
            // 投递失败时没有 STA 任务来恢复等待。与关闭串行化，不能在撤销后重新挂起。
            const std::lock_guard lock(self.waitMutex);
            if (self.commandWait)
            {
                ::SetThreadpoolWait(self.commandWait, self.ipc.CommandEvent(), nullptr);
            }
        }
    }

    HRESULT Listen() noexcept
    {
        if (!ipc.CommandEvent())
        {
            return S_OK;
        }
        commandWait = ::CreateThreadpoolWait(OnCommand, this, nullptr);
        if (!commandWait)
        {
            return base::core::HResultFromLastError();
        }
        ::SetThreadpoolWait(commandWait, ipc.CommandEvent(), nullptr);
        return S_OK;
    }

    HRESULT Start()
    {
        const auto& test = options.testEnvironment;
        std::wstring dataRoot;
        if (test)
        {
            dataRoot = test->dataRoot;
        }
        else
        {
            auto local = base::os::GetKnownFolder(FOLDERID_LocalAppData);
            RETURN_IF_FAILED(local.Error());
            dataRoot = base::os::JoinPath(local.Value(), contracts::ids::kAppDataFolder);
        }
        if (dataRoot.empty())
        {
            return E_OUTOFMEMORY;
        }
        logDirectory = base::os::JoinPath(dataRoot, contracts::ids::kLogsFolder);
        base::log::InitializeLogging({logDirectory, L"engine"});
        FlushStartupTiming();

        auto os = test ? gp::Result<base::os::OsInfo>(test->os) : base::os::QueryOsInfo();
        RETURN_IF_FAILED(os.Error());
        const std::wstring root = test ? test->registryRoot : contracts::ids::kRegistryRoot;
        config = base::config::ConfigStore(base::config::CreateRegistryBackend(HKEY_CURRENT_USER, root));
        if (!config.Backend())
        {
            return E_OUTOFMEMORY;
        }
        base::config::MigrationRunner migration;
        migration.Register(0, [](base::config::ConfigStore&) { return S_OK; });
        RETURN_IF_FAILED(migration.Run(config, contracts::settings::kSchemaVersion));

        guard.emplace(config);
        auto inputs = safety::ReadSafeModeInputs(*guard, config, os.Value());
        RETURN_IF_FAILED(inputs.Error());
        if (test)
        {
            inputs.Value().shiftDown = test->shiftDown;
        }
        const auto decision = safety::EvaluateSafeMode(inputs.Value());
        systemInfo = std::move(os).Value();
        crashDirectory = base::os::JoinPath(dataRoot, contracts::ids::kCrashFolder);
        if (!decision.active)
        {
            RETURN_IF_FAILED(guard->Arm());
            armed = true;
        }

        ipcError = ipc.Open(Prefix(), static_cast<uint32_t>(options.loadPath));
        if (FAILED(ipcError))
        {
            GP_LOG_WARN("runtime", "shared state unavailable: hr=0x{:08X}", static_cast<uint32_t>(ipcError));
            SetError(ipcError, "ipc");
        }
        exitRequest = config.Get(contracts::settings::general::kSafeModeExitRequest);
        changes.emplace(thread, kSettingsWindowMs, [this] { OnConfigChanged(); });
        RETURN_IF_FAILED(watcher.Start(HKEY_CURRENT_USER, root, [this] { (void)changes->Trigger(); }, 0));
        RETURN_IF_FAILED(Listen());
        if (decision.active)
        {
            ipc.state.safeModeReason = decision.reason;
            Publish(EngineStatus::SafeMode);
            return S_OK;
        }
        return StartFeatures();
    }

    void OnConfigChanged() noexcept
    {
        if (finishing || ipc.state.status != EngineStatus::SafeMode)
        {
            Reload();
            return;
        }
        const auto request = config.Get(contracts::settings::general::kSafeModeExitRequest);
        if (!request || request == exitRequest)
        {
            return;
        }
        exitRequest = request;
        // 退出仅解除临时按键保护。系统版本、持久强制开关与失败计数仍须通过检查。
        auto inputs = safety::ReadSafeModeInputs(*guard, config, systemInfo);
        if (!inputs)
        {
            SetError(inputs.Error(), "safe_mode");
            Publish(EngineStatus::SafeMode);
            return;
        }
        inputs.Value().shiftDown = false;
        const auto decision = safety::EvaluateSafeMode(inputs.Value());
        if (decision.active)
        {
            ipc.state.safeModeReason = decision.reason;
            Publish(EngineStatus::SafeMode);
            return;
        }
        ipc.state.safeModeReason = SafeModeReason::None;
        SetError(S_OK, "");
        paused = false;
        const HRESULT hr = safety::GuardedCall("runtime.resume", [this] { return StartFeatures(); });
        if (FAILED(hr))
        {
            Finish(ShutdownReason::Abnormal, hr);
        }
    }

    HRESULT StartFeatures()
    {
        if (!armed || manager)
        {
            RETURN_IF_FAILED(guard->Arm());
            armed = true;
        }
        if (manager)
        {
            // 宿主临时进入安全模式时仍持有原服务和功能实例。
            manager->StartAll();
            Publish(Health());
            return S_OK;
        }
        const HRESULT hr = safety::InstallExceptionRecorder(options.module, crashDirectory);
        RETURN_IF_FAILED(hr);
        recorder = hr == S_OK;

        Publish(EngineStatus::Starting);
        if (options.registerServices)
        {
            services.Register(std::make_shared<StartupContext>(StartupContext{config, options.loadPath}));
            options.registerServices(services, thread);
        }
        manager = std::make_unique<FeatureManager>(
            services, config, systemInfo, [this](std::span<const FeatureSnapshot> features) { OnFeatures(features); });
        manager->Register(options.features);
        // 未启用的功能不会产生状态变更回调，初始快照也必须完整上报。
        ipc.UpdateFeatures(manager->Snapshot());
        manager->StartAll();

        Publish(Health());
        return S_OK;
    }

    void Finish(ShutdownReason reason, HRESULT error = S_OK, uint64_t ack = 0, bool upgrade = false) noexcept
    {
        if (finishing)
        {
            return;
        }
        finishing = true;
        independentUnload = ack != 0 && !upgrade;
        Publish(EngineStatus::Stopping);
        watcher.Stop();
        changes.reset();
        PTP_WAIT wait = nullptr;
        {
            const std::lock_guard lock(waitMutex);
            wait = std::exchange(commandWait, nullptr);
        }
        if (wait)
        {
            ::SetThreadpoolWait(wait, nullptr, nullptr);
            ::WaitForThreadpoolWaitCallbacks(wait, TRUE);
            ::CloseThreadpoolWait(wait);
        }
        // 仅显式卸载需要等待外部队列。Shell 退出时 UI 线程可能正在等待引擎关闭。
        std::optional<UnloadScope> scope;
        if (ack)
        {
            error = safety::GuardedCall("runtime.unload.begin", [&] {
                scope.emplace(
                    [weak = weak_from_this()](HRESULT result) {
                        if (auto self = weak.lock())
                        {
                            // 不在 UI 线程触碰 IPC。投递失败由 STA 的一次性期限兜底。
                            (void)self->thread.Post([weak, result] {
                                if (auto active = weak.lock())
                                {
                                    active->CompleteUnload(result);
                                }
                            });
                        }
                    },
                    upgrade);
            });
        }
        if (manager)
        {
            manager->StopAll();
            manager.reset();
        }
        // RuleStore 析构也可能提交还原任务，必须纳入同一批次。
        services.Clear();
        options.registerServices = nullptr;
        if (scope)
        {
            pendingUnload = ack;
            const auto hr = safety::GuardedCall("runtime.unload.deadline", [&]() -> HRESULT {
                const auto timer =
                    thread.PostDelayed([this] { CompleteUnload(HRESULT_FROM_WIN32(ERROR_TIMEOUT)); }, kUnloadTimeoutMs);
                return timer ? S_OK : E_FAIL;
            });
            if (FAILED(hr))
            {
                CompleteUnload(hr);
            }
            return;
        }
        CompleteFinish(reason, error, ack);
    }

    void CompleteUnload(HRESULT result) noexcept
    {
        // 超时、意外退出和最后一次 UI 回调竞争时，只由 STA 发布一次最终状态。
        if (const auto ack = std::exchange(pendingUnload, 0))
        {
            CompleteFinish(ShutdownReason::Unload, result, ack);
        }
    }

    void CompleteFinish(ShutdownReason reason, HRESULT error, uint64_t ack) noexcept
    {
        if (armed && reason != ShutdownReason::Abnormal)
        {
            const HRESULT hr = guard->Disarm();
            if (FAILED(hr))
            {
                GP_LOG_ERROR("runtime", "crash guard disarm failed: hr=0x{:08X}", static_cast<uint32_t>(hr));
            }
        }
        guard.reset();
        config = base::config::ConfigStore(nullptr);
        if (ack)
        {
            ipc.state.commandAckSeq = ack;
        }
        ipc.state.safeModeReason = SafeModeReason::None;
        if (ack && FAILED(error))
        {
            GP_LOG_ERROR("runtime", "unload cleanup failed: hr=0x{:08X}", static_cast<uint32_t>(error));
        }
        SetError(error, FAILED(error) ? (ack ? "unload" : "initialize") : "");
        Publish(FAILED(error) ? EngineStatus::Faulted : EngineStatus::NotLoaded);
        ipc.Close();
        if (recorder)
        {
            safety::UninstallExceptionRecorder();
        }
        (void)thread.Stop(0);
    }
};

Runtime& Runtime::Instance() noexcept
{
    static Runtime runtime;
    return runtime;
}

HRESULT Runtime::Initialize(const RuntimeOptions& options) noexcept
try
{
    MarkStartup(StartupEvent::Initialize);
    const std::lock_guard lock(m_mutex);
    if (m_session && !m_session->Done())
    {
        return S_FALSE;
    }
    const auto& test = options.testEnvironment;
    if (!options.module || (test && (test->namePrefix.empty() || test->registryRoot.empty() || test->dataRoot.empty())))
    {
        return E_INVALIDARG;
    }

    auto session = std::make_shared<Session>(options);
    if (!session->done)
    {
        return base::core::HResultFromLastError();
    }
    RETURN_IF_FAILED(session->thread.StartWithExitHandler([weak = std::weak_ptr<Session>(session)] {
        // WM_QUIT 或 GetMessage 失败会跳过队列里的关闭请求。此时窗口和 COM 仍然可用。
        if (auto active = weak.lock(); active && active->admission == S_OK)
        {
            if (active->pendingUnload)
            {
                active->CompleteUnload(E_ABORT);
            }
            else if (!active->finishing)
            {
                active->Finish(ShutdownReason::Abnormal);
            }
        }
    }));
    // 只等待互斥体判定。磁盘、注册表和所有外部回调都在返回后异步处理。
    RETURN_IF_FAILED(session->thread.InvokeSync(
        [session] { session->admission = safety::GuardedCall("runtime.admit", [&] { return session->Admit(); }); },
        1000));
    if (session->admission != S_OK)
    {
        return session->admission;
    }
    RETURN_IF_FAILED(session->thread.Post([session] {
        const HRESULT hr = safety::GuardedCall("runtime.initialize", [&] { return session->Start(); });
        if (FAILED(hr))
        {
            GP_LOG_ERROR("runtime", "initialize failed: hr=0x{:08X}", static_cast<uint32_t>(hr));
            // 迁移和安全检查可能早于 IPC 初始化失败，仍尽量向宿主发布故障。
            if (session->ipc.state.enginePid == 0)
            {
                (void)safety::GuardedCall("runtime.fault.publish", [&] {
                    return session->ipc.Open(session->Prefix(), static_cast<uint32_t>(session->options.loadPath));
                });
            }
            session->Finish(ShutdownReason::Abnormal, hr);
        }
    }));
    m_session = std::move(session);
    return S_OK;
}
CATCH_RETURN()

void Runtime::Shutdown(ShutdownReason reason) noexcept
{
    std::shared_ptr<Session> session;
    {
        const std::lock_guard lock(m_mutex);
        session = m_session;
    }
    if (!session)
    {
        return;
    }
    if (!session->Done())
    {
        const bool current = session->thread.IsCurrentThread();
        (void)safety::GuardedCall("runtime.shutdown",
                                  [&] { return session->thread.Post([session, reason] { session->Finish(reason); }); });
        if (current)
        {
            return;
        }
        if (::WaitForSingleObject(session->done.get(), kShutdownTimeoutMs) != WAIT_OBJECT_0)
        {
            GP_LOG_WARN("runtime", "shutdown still pending after {} ms", kShutdownTimeoutMs);
            return;
        }
    }
    const std::lock_guard lock(m_mutex);
    if (m_session == session)
    {
        m_session.reset();
    }
}

bool Runtime::CanRestartAfterUnload() const noexcept
{
    // TAP 工厂可同步重入。不能阻塞等待另一次 Initialize 或 Shutdown。
    const std::unique_lock lock(m_mutex, std::try_to_lock);
    return lock && m_session && m_session->Done() && m_session->status.load() == EngineStatus::NotLoaded &&
           m_session->independentUnload;
}

EngineStatus Runtime::Status() const noexcept
{
    const std::lock_guard lock(m_mutex);
    return m_session ? m_session->status.load() : EngineStatus::NotLoaded;
}
} // namespace gp::engine::runtime
