#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/ipc/shared_memory.h>
#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/base/os/paths.h>
#include <gp/base/pe/module_identity.h>
#include <gp/base/pe/pe_image.h>
#include <gp/base/pe/symbol_cache.h>
#include <gp/base/pe/symbol_request.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/protocol.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/engine/safety/guarded_call.h>
#include <gp/engine/symbols/symbol_resolver.h>

#include "dll_notification.h"
#include "pattern_matcher.h"

#include <wil/resource.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gp::engine::symbols
{
namespace
{

constexpr DWORD kCacheMutexTimeoutMs = 5000U;
constexpr uint32_t kNegativeCacheRva = 0xFFFFFFFFU;
constexpr HRESULT kHostOfflineHResult = HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE);
constexpr std::string_view kHostOfflineErrorSource = "symbols:host_offline";

enum class ItemState
{
    PendingModule,
    PendingLocalCheck,
    WaitingHost,
    Done,
};

enum class HostWaitOutcome
{
    None,
    Signaled,
    TimedOut,
};

enum class HostPresence
{
    Online,
    OfflineWithSharedState,
    UnknownNoSharedState,
};

struct SymbolKey
{
    std::wstring cacheKey;
    std::string symbolName;

    [[nodiscard]] auto operator<=>(const SymbolKey&) const noexcept = default;
};

struct OwnedRequirementItem
{
    std::wstring rawModule;
    std::wstring moduleKey;
    std::wstring cacheKey;
    std::string symbol;
    bool decorated = false;
    std::vector<detail::OwnedPatternFallback> fallbacks;
    bool optional = false;

    ItemState state = ItemState::PendingModule;
    bool inCurrentBatch = false;
    void* address = nullptr;
    ResolvedSymbol::Source source = ResolvedSymbol::Source::NotFound;
};

struct ResolveJob
{
    std::string requester;
    std::vector<OwnedRequirementItem> items;
    std::function<void(std::span<const ResolvedSymbol>)> onDone;

    [[nodiscard]] bool IsAllItemsDone() const noexcept
    {
        return std::all_of(items.begin(), items.end(),
                           [](const OwnedRequirementItem& item) { return item.state == ItemState::Done; });
    }
};

struct LoadedDllEvent
{
    std::wstring baseKey;
    std::wstring fullPath;
};

std::wstring MakeObjectName(std::wstring_view prefix, std::wstring_view baseName)
{
    std::wstring result(baseName);
    if (!prefix.empty())
    {
        const size_t slashPos = result.find(L'\\');
        if (slashPos != std::wstring::npos)
        {
            result.insert(slashPos + 1U, prefix);
        }
        else
        {
            result.insert(0U, prefix);
        }
    }
    return result;
}

std::wstring ResolveCacheDirectory(const SymbolResolverOptions& options)
{
    if (!options.cacheDirectory.empty())
    {
        return options.cacheDirectory;
    }
    const auto localAppData = base::os::GetKnownFolder(FOLDERID_LocalAppData);
    if (localAppData.Failed())
    {
        return {};
    }
    return base::os::JoinPath(localAppData.Value(), contracts::ids::kAppDataFolder, contracts::ids::kCacheFolder);
}

std::wstring NormalizeModuleKey(std::wstring_view rawModule) noexcept
{
    const std::wstring_view trimmed = base::core::Trim(rawModule);
    if (trimmed.empty())
    {
        return {};
    }

    size_t fileStart = 0U;
    for (size_t i = 0U; i < trimmed.size(); ++i)
    {
        if (trimmed[i] == L'\\' || trimmed[i] == L'/')
        {
            fileStart = i + 1U;
        }
    }

    const std::wstring_view fileName = trimmed.substr(fileStart);
    if (fileName.empty())
    {
        return {};
    }

    std::wstring lower = base::core::ToLower(fileName);
    if (!lower.empty() && lower.find(L'.') == std::wstring::npos)
    {
        try
        {
            lower.append(L".dll");
        }
        catch (...)
        {
            return {};
        }
    }
    return lower;
}

bool ContainsForbiddenLineCharsWide(std::wstring_view text) noexcept
{
    for (const wchar_t ch : text)
    {
        if (ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == L'\0')
        {
            return true;
        }
    }
    return false;
}

bool ContainsForbiddenLineCharsUtf8(std::string_view text) noexcept
{
    for (const char ch : text)
    {
        if (ch == '\t' || ch == '\r' || ch == '\n' || ch == '\0')
        {
            return true;
        }
    }
    return false;
}

bool IsValidSymbolRequest(const base::pe::SymbolRequest& req) noexcept
{
    return !req.modulePath.empty() && !req.cacheKey.empty() && !req.symbolName.empty() &&
           !ContainsForbiddenLineCharsWide(req.modulePath) && !ContainsForbiddenLineCharsWide(req.cacheKey) &&
           !ContainsForbiddenLineCharsUtf8(req.symbolName);
}

wil::unique_hmodule TryPinLoadedModule(const std::wstring& rawModule, const std::wstring& knownFullPath) noexcept
{
    HMODULE pinned = nullptr;
    if (!rawModule.empty() && ::GetModuleHandleExW(0U, rawModule.c_str(), &pinned) != FALSE && pinned != nullptr)
    {
        return wil::unique_hmodule(pinned);
    }
    if (!knownFullPath.empty() && ::GetModuleHandleExW(0U, knownFullPath.c_str(), &pinned) != FALSE &&
        pinned != nullptr)
    {
        return wil::unique_hmodule(pinned);
    }
    return {};
}

} // namespace

struct SymbolResolver::Impl : public std::enable_shared_from_this<SymbolResolver::Impl>
{
    runtime::EngineThread& m_engineThread;
    SymbolResolverOptions m_options;

    std::wstring m_cacheDir;
    std::wstring m_cacheFilePath;
    std::wstring m_requestFilePath;
    std::wstring m_cacheMutexName;
    std::wstring m_requestMutexName;
    std::wstring m_requestEventName;
    std::wstring m_responseEventName;
    std::wstring m_sharedStateName;
    std::wstring m_engineStatusEventName;

    std::atomic<bool> m_stopping{false};

    PTP_WORK m_work = nullptr;
    PTP_WAIT m_hostWait = nullptr;

    // 供调用方入队与线程池唤醒状态传递的短临界区锁（绝不在持有期间执行 I/O 或模块 API）
    std::mutex m_stateMutex;
    std::vector<std::shared_ptr<ResolveJob>> m_incomingJobs;
    bool m_flushScheduled = false;
    HostWaitOutcome m_hostWaitOutcome = HostWaitOutcome::None;

    // 专供 LdrDllNotification 回调使用的独立纯内存短锁（严禁与任何其他锁嵌套，彻底杜绝 Loader Lock 死锁）
    std::mutex m_notifyMutex;
    std::set<std::wstring> m_watchingModules;
    std::vector<LoadedDllEvent> m_loadedEvents;

    // 串行化后台模块解析、缓存读写与宿主单飞批次调度的工作锁
    std::mutex m_workerMutex;
    detail::DllLoadNotification m_dllNotification;
    bool m_dllNotificationRegistered = false;
    std::map<std::wstring, std::wstring> m_knownModulePaths;
    std::vector<std::shared_ptr<ResolveJob>> m_activeJobs;
    std::vector<base::pe::SymbolRequest> m_pendingHostRequests;
    std::set<SymbolKey> m_inFlightKeys;
    bool m_hostRequestInFlight = false;
    base::ipc::NamedEvent m_requestEvent;
    base::ipc::NamedEvent m_responseEvent;

    Impl(runtime::EngineThread& engineThread, SymbolResolverOptions options)
        : m_engineThread(engineThread), m_options(std::move(options))
    {
        m_cacheDir = ResolveCacheDirectory(m_options);
        if (!m_cacheDir.empty())
        {
            m_cacheFilePath = base::os::JoinPath(m_cacheDir, contracts::ids::kSymbolCacheFile);
            m_requestFilePath = base::os::JoinPath(m_cacheDir, contracts::ids::kSymbolRequestFile);
        }

        const std::wstring_view prefix = m_options.objectNamePrefix;
        m_cacheMutexName = MakeObjectName(prefix, contracts::ids::kSymbolCacheMutex);
        m_requestMutexName = MakeObjectName(prefix, contracts::ids::kSymbolRequestMutex);
        m_requestEventName = MakeObjectName(prefix, contracts::ids::kSymbolRequestEvent);
        m_responseEventName = MakeObjectName(prefix, contracts::ids::kSymbolResponseEvent);
        m_sharedStateName = MakeObjectName(prefix, contracts::ids::kSharedStateName);
        m_engineStatusEventName = MakeObjectName(prefix, contracts::ids::kEngineStatusEvent);

        m_work = ::CreateThreadpoolWork(OnWorkCallback, this, nullptr);
        m_hostWait = ::CreateThreadpoolWait(OnHostWaitCallback, this, nullptr);
        if (m_work == nullptr || m_hostWait == nullptr)
        {
            GP_LOG_ERROR("symbols", "failed to create threadpool primitives for SymbolResolver");
        }
    }

    ~Impl() noexcept
    {
        Shutdown();
    }

    void Shutdown() noexcept
    {
        const bool alreadyStopping = m_stopping.exchange(true, std::memory_order_acq_rel);
        if (alreadyStopping)
        {
            return;
        }

        // 先注销 DLL 通知并排空线程池等待回调与工作项，全过程不持有任何业务锁，避免与回调互锁
        m_dllNotification.Unregister();

        if (m_hostWait != nullptr)
        {
            ::SetThreadpoolWait(m_hostWait, nullptr, nullptr);
            ::WaitForThreadpoolWaitCallbacks(m_hostWait, TRUE);
            ::CloseThreadpoolWait(m_hostWait);
            m_hostWait = nullptr;
        }

        if (m_work != nullptr)
        {
            ::WaitForThreadpoolWorkCallbacks(m_work, TRUE);
            ::CloseThreadpoolWork(m_work);
            m_work = nullptr;
        }

        {
            const std::lock_guard lock(m_workerMutex);
            m_activeJobs.clear();
            m_pendingHostRequests.clear();
            m_inFlightKeys.clear();
            m_requestEvent.Close();
            m_responseEvent.Close();
        }
        {
            const std::lock_guard lock(m_stateMutex);
            m_incomingJobs.clear();
        }
        {
            const std::lock_guard lock(m_notifyMutex);
            m_watchingModules.clear();
            m_loadedEvents.clear();
        }
    }

    [[nodiscard]] bool IsStopping() const noexcept
    {
        return m_stopping.load(std::memory_order_acquire);
    }

    void SubmitWork() noexcept
    {
        if (!IsStopping() && m_work != nullptr)
        {
            ::SubmitThreadpoolWork(m_work);
        }
    }

    void EnqueueJob(std::shared_ptr<ResolveJob> job) noexcept
    {
        if (IsStopping() || !job)
        {
            return;
        }

        // 空需求集直接投递至引擎线程完成回调
        if (job->items.empty())
        {
            DispatchCompletedJobs({}, {std::move(job)}, false);
            return;
        }

        // 若线程池原语未能创建，优雅降级把全部符号标记为 NotFound 并在引擎线程回调
        if (m_work == nullptr || m_hostWait == nullptr)
        {
            for (auto& item : job->items)
            {
                item.state = ItemState::Done;
                item.address = nullptr;
                item.source = ResolvedSymbol::Source::NotFound;
            }
            DispatchCompletedJobs({}, {std::move(job)}, false);
            return;
        }

        bool needScheduleFlush = false;
        {
            const std::lock_guard lock(m_stateMutex);
            try
            {
                m_incomingJobs.push_back(std::move(job));
            }
            catch (...)
            {
                return;
            }
            if (!m_flushScheduled)
            {
                m_flushScheduled = true;
                needScheduleFlush = true;
            }
        }

        if (!needScheduleFlush)
        {
            return;
        }

        // 在引擎线程当前轮次调用时，通过同线程下一拍 Post 实现零延迟攒批合并（同一轮 StartAll 的各功能自动合并）
        if (m_engineThread.IsCurrentThread())
        {
            std::weak_ptr<Impl> weakSelf = shared_from_this();
            const HRESULT postHr = m_engineThread.Post([weakSelf]() noexcept {
                if (const auto self = weakSelf.lock(); self && !self->IsStopping())
                {
                    {
                        const std::lock_guard lock(self->m_stateMutex);
                        self->m_flushScheduled = false;
                    }
                    self->SubmitWork();
                }
            });
            if (SUCCEEDED(postHr))
            {
                return;
            }
        }

        {
            const std::lock_guard lock(m_stateMutex);
            m_flushScheduled = false;
        }
        SubmitWork();
    }

    static void OnDllLoadedThunk(void* context, std::wstring_view baseDllName, std::wstring_view fullDllName) noexcept
    {
        auto* self = static_cast<Impl*>(context);
        if (self == nullptr || self->IsStopping())
        {
            return;
        }

        const std::wstring baseKey = NormalizeModuleKey(!baseDllName.empty() ? baseDllName : fullDllName);
        if (baseKey.empty())
        {
            return;
        }

        bool matched = false;
        {
            const std::lock_guard lock(self->m_notifyMutex);
            if (self->m_watchingModules.contains(baseKey))
            {
                try
                {
                    self->m_loadedEvents.push_back({baseKey, std::wstring(fullDllName)});
                    matched = true;
                }
                catch (...)
                {
                }
            }
        }

        if (matched)
        {
            self->SubmitWork();
        }
    }

    static void CALLBACK OnHostWaitCallback(PTP_CALLBACK_INSTANCE, void* context, PTP_WAIT,
                                            TP_WAIT_RESULT waitResult) noexcept
    {
        auto* self = static_cast<Impl*>(context);
        if (self == nullptr || self->IsStopping())
        {
            return;
        }

        {
            const std::lock_guard lock(self->m_stateMutex);
            self->m_hostWaitOutcome =
                (waitResult == WAIT_OBJECT_0) ? HostWaitOutcome::Signaled : HostWaitOutcome::TimedOut;
        }
        self->SubmitWork();
    }

    static void CALLBACK OnWorkCallback(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) noexcept
    {
        auto* self = static_cast<Impl*>(context);
        if (self == nullptr || self->IsStopping())
        {
            return;
        }
        (void)safety::GuardedCall("symbols.worker", [self]() { self->RunWorkerLoop(); });
    }

    [[nodiscard]] base::pe::SymbolCache LoadSymbolCacheSynchronized() const noexcept
    {
        if (m_cacheFilePath.empty())
        {
            return {};
        }

        auto mutexRes = base::ipc::NamedMutex::Create(m_cacheMutexName);
        if (mutexRes.Failed())
        {
            GP_LOG_WARN("symbols", "open cache mutex failed: hr=0x{:08X}", static_cast<uint32_t>(mutexRes.Error()));
            return base::pe::SymbolCache::Load(m_cacheFilePath);
        }

        const auto waitRes = mutexRes.Value().Lock(kCacheMutexTimeoutMs);
        if (waitRes != base::ipc::WaitResult::Signaled && waitRes != base::ipc::WaitResult::Abandoned)
        {
            GP_LOG_WARN("symbols", "lock cache mutex timed out");
            return {};
        }
        GP_SCOPE_EXIT
        {
            (void)mutexRes.Value().Unlock();
        };

        return base::pe::SymbolCache::Load(m_cacheFilePath);
    }

    void InvalidateModuleInCacheSynchronized(std::wstring_view cacheKey) const noexcept
    {
        if (m_cacheFilePath.empty() || cacheKey.empty())
        {
            return;
        }

        auto mutexRes = base::ipc::NamedMutex::Create(m_cacheMutexName);
        if (mutexRes.Failed())
        {
            return;
        }

        const auto waitRes = mutexRes.Value().Lock(kCacheMutexTimeoutMs);
        if (waitRes != base::ipc::WaitResult::Signaled && waitRes != base::ipc::WaitResult::Abandoned)
        {
            return;
        }
        GP_SCOPE_EXIT
        {
            (void)mutexRes.Value().Unlock();
        };

        base::pe::CacheLoadStatus status = base::pe::CacheLoadStatus::Ok;
        base::pe::SymbolCache latest = base::pe::SymbolCache::Load(m_cacheFilePath, &status);
        if (status == base::pe::CacheLoadStatus::Ok && latest.RemoveModule(cacheKey) > 0U)
        {
            const HRESULT saveHr = latest.Save(m_cacheFilePath);
            if (FAILED(saveHr))
            {
                GP_LOG_WARN("symbols", "failed to save cache after invalidation: hr=0x{:08X}",
                            static_cast<uint32_t>(saveHr));
            }
        }
    }

    [[nodiscard]] HostPresence QueryHostPresence() const noexcept
    {
        auto sectionRes = base::ipc::SharedSection<contracts::ipc::SharedStateV1>::OpenExisting(
            m_sharedStateName, contracts::ipc::kSharedStateMagic, contracts::ipc::kSharedStateVersion);
        if (sectionRes.Failed())
        {
            return HostPresence::UnknownNoSharedState;
        }

        auto& host = sectionRes.Value().Get()->host;
        const std::atomic_ref<uint64_t> seq(host.commandSeq);
        uint32_t hostPid = 0U;
        bool consistent = false;

        for (uint32_t attempt = 0U; attempt < contracts::ipc::kSeqLockMaxReadRetries; ++attempt)
        {
            const uint64_t before = seq.load(std::memory_order_acquire);
            if (!contracts::ipc::IsSeqWriteInProgress(before))
            {
                const uint32_t sampledPid = std::atomic_ref<uint32_t>(host.hostPid).load(std::memory_order_relaxed);
                std::atomic_thread_fence(std::memory_order_acquire);
                if (contracts::ipc::IsSeqSnapshotConsistent(before, seq.load(std::memory_order_relaxed)))
                {
                    hostPid = sampledPid;
                    consistent = true;
                    break;
                }
            }
            YieldProcessor();
        }

        if (!consistent)
        {
            hostPid = std::atomic_ref<uint32_t>(host.hostPid).load(std::memory_order_acquire);
        }

        return hostPid != 0U ? HostPresence::Online : HostPresence::OfflineWithSharedState;
    }

    void RecordSharedStateReasonOnEngineThread(HRESULT hr, std::string_view reason) const noexcept
    {
        auto sectionRes = base::ipc::SharedSection<contracts::ipc::SharedStateV1>::OpenExisting(
            m_sharedStateName, contracts::ipc::kSharedStateMagic, contracts::ipc::kSharedStateVersion);
        if (sectionRes.Failed())
        {
            return;
        }

        auto& engineSec = sectionRes.Value().Get()->engine;
        std::atomic_ref<uint64_t> sequence(engineSec.statusSeq);
        const uint64_t odd = sequence.load(std::memory_order_relaxed) | 1ULL;
        sequence.store(odd, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acq_rel);

        std::atomic_ref<HRESULT>(engineSec.lastError).store(hr, std::memory_order_relaxed);

        char reasonBuf[contracts::ipc::kErrorSourceCapacity] = {};
        if (!reason.empty())
        {
            std::copy_n(reason.data(), std::min(reason.size(), sizeof(reasonBuf) - 1U), reasonBuf);
        }
        for (size_t i = 0U; i < sizeof(reasonBuf); ++i)
        {
            std::atomic_ref<char>(engineSec.lastErrorSource[i]).store(reasonBuf[i], std::memory_order_relaxed);
        }

        sequence.store(odd + 1ULL, std::memory_order_release);

        auto statusEvt = base::ipc::NamedEvent::Open(m_engineStatusEventName);
        if (statusEvt.Ok())
        {
            (void)statusEvt.Value().Set();
        }
    }

    void AddPendingHostRequest(base::pe::SymbolRequest req)
    {
        if (!IsValidSymbolRequest(req))
        {
            return;
        }
        const auto exists = std::any_of(m_pendingHostRequests.begin(), m_pendingHostRequests.end(),
                                        [&req](const base::pe::SymbolRequest& existing) {
                                            return existing.cacheKey == req.cacheKey &&
                                                   existing.symbolName == req.symbolName;
                                        });
        if (!exists)
        {
            m_pendingHostRequests.push_back(std::move(req));
        }
    }

    [[nodiscard]] bool HasPendingInputs() noexcept
    {
        {
            const std::lock_guard lock(m_stateMutex);
            if (!m_incomingJobs.empty() || m_hostWaitOutcome != HostWaitOutcome::None)
            {
                return true;
            }
        }
        {
            const std::lock_guard lock(m_notifyMutex);
            if (!m_loadedEvents.empty())
            {
                return true;
            }
        }
        return false;
    }

    void DispatchCompletedJobs([[maybe_unused]] std::string_view contextTag,
                               std::vector<std::shared_ptr<ResolveJob>> completedJobs,
                               bool recordHostOffline) noexcept
    {
        if (completedJobs.empty() && !recordHostOffline)
        {
            return;
        }
        if (IsStopping())
        {
            return;
        }

        std::weak_ptr<Impl> weakSelf = shared_from_this();
        const HRESULT postHr = m_engineThread.Post(
            [weakSelf, jobs = std::move(completedJobs), recordHostOffline]() noexcept {
                const auto self = weakSelf.lock();
                if (!self || self->IsStopping())
                {
                    return;
                }

                if (recordHostOffline)
                {
                    self->RecordSharedStateReasonOnEngineThread(kHostOfflineHResult, kHostOfflineErrorSource);
                }

                for (const auto& job : jobs)
                {
                    if (!job || !job->onDone || self->IsStopping())
                    {
                        continue;
                    }

                    std::vector<ResolvedSymbol> results;
                    try
                    {
                        results.reserve(job->items.size());
                    }
                    catch (...)
                    {
                        continue;
                    }

                    bool allRequiredFound = true;
                    size_t resolvedCount = 0U;
                    for (const auto& item : job->items)
                    {
                        results.push_back({item.symbol, item.address, item.source});
                        if (item.source != ResolvedSymbol::Source::NotFound && item.address != nullptr)
                        {
                            ++resolvedCount;
                        }
                        else if (!item.optional)
                        {
                            allRequiredFound = false;
                        }
                    }

                    if (allRequiredFound)
                    {
                        GP_LOG_INFO("symbols", "resolved '{}' ok ({}/{} symbols)", job->requester, resolvedCount,
                                    job->items.size());
                    }
                    else
                    {
                        GP_LOG_WARN("symbols", "resolved '{}' incomplete ({}/{} symbols, missing required)",
                                    job->requester, resolvedCount, job->items.size());
                    }

                    (void)safety::GuardedCall("symbols.callback", [&]() { job->onDone(results); });
                }
            });

        if (FAILED(postHr))
        {
            GP_LOG_DEBUG("symbols", "engine thread stopped before symbol callback delivery: hr=0x{:08X}",
                         static_cast<uint32_t>(postHr));
        }
    }

    void CompleteHostBatchLocked(HostWaitOutcome outcome)
    {
        if (outcome == HostWaitOutcome::TimedOut)
        {
            GP_LOG_WARN("symbols", "host symbol response timed out after {} ms", m_options.responseTimeoutMs);
            for (auto& job : m_activeJobs)
            {
                for (auto& item : job->items)
                {
                    if (item.state == ItemState::WaitingHost && item.inCurrentBatch)
                    {
                        item.address = nullptr;
                        item.source = ResolvedSymbol::Source::NotFound;
                        item.inCurrentBatch = false;
                        item.state = ItemState::Done;
                    }
                }
            }
            m_hostRequestInFlight = false;
            m_inFlightKeys.clear();
            return;
        }

        // 收到宿主响应：重新加载本地缓存并按模块分组校验可执行节
        base::pe::SymbolCache cache = LoadSymbolCacheSynchronized();

        struct LoadedModuleContext
        {
            wil::unique_hmodule handle;
            base::pe::PeImage image;
            std::wstring cacheKey;
            bool valid = false;
            bool cacheInvalidated = false;
        };
        std::map<std::wstring, LoadedModuleContext> moduleContexts;

        for (auto& job : m_activeJobs)
        {
            for (auto& item : job->items)
            {
                if (item.state != ItemState::WaitingHost || !item.inCurrentBatch)
                {
                    continue;
                }

                auto ctxIt = moduleContexts.find(item.moduleKey);
                if (ctxIt == moduleContexts.end())
                {
                    LoadedModuleContext ctx;
                    const auto knownIt = m_knownModulePaths.find(item.moduleKey);
                    const std::wstring knownPath =
                        (knownIt != m_knownModulePaths.end()) ? knownIt->second : std::wstring{};
                    ctx.handle = TryPinLoadedModule(item.rawModule, knownPath);
                    if (ctx.handle)
                    {
                        auto pathRes = base::os::GetModulePath(ctx.handle.get());
                        auto peRes = base::pe::PeImage::FromModule(ctx.handle.get());
                        if (pathRes.Ok() && peRes.Ok())
                        {
                            auto idRes = base::pe::ComputeIdentity(peRes.Value(), pathRes.Value());
                            if (idRes.Ok())
                            {
                                ctx.cacheKey = idRes.Value().ToCacheKey();
                                ctx.image = std::move(peRes).Value();
                                ctx.valid = !ctx.cacheKey.empty();
                            }
                        }
                    }
                    ctxIt = moduleContexts.emplace(item.moduleKey, std::move(ctx)).first;
                }

                auto& modCtx = ctxIt->second;
                item.inCurrentBatch = false;

                if (!modCtx.valid || modCtx.cacheInvalidated || modCtx.cacheKey != item.cacheKey)
                {
                    item.address = nullptr;
                    item.source = ResolvedSymbol::Source::NotFound;
                    item.state = ItemState::Done;
                    continue;
                }

                const auto rvaOpt = cache.Lookup(modCtx.cacheKey, item.symbol);
                if (!rvaOpt.has_value() || *rvaOpt == kNegativeCacheRva)
                {
                    item.address = nullptr;
                    item.source = ResolvedSymbol::Source::NotFound;
                    item.state = ItemState::Done;
                    continue;
                }

                const uint32_t rva = *rvaOpt;
                if (!modCtx.image.IsExecutableRva(rva))
                {
                    GP_LOG_WARN("symbols",
                                "host returned non-executable rva 0x{:08X} for '{}' in '{}': invalidating module cache",
                                rva, item.symbol, modCtx.cacheKey);
                    modCtx.cacheInvalidated = true;
                    cache.RemoveModule(modCtx.cacheKey);
                    InvalidateModuleInCacheSynchronized(modCtx.cacheKey);
                    item.address = nullptr;
                    item.source = ResolvedSymbol::Source::NotFound;
                    item.state = ItemState::Done;
                    continue;
                }

                item.address = reinterpret_cast<void*>(modCtx.image.BaseAddress() + static_cast<uintptr_t>(rva));
                item.source = ResolvedSymbol::Source::HostResolved;
                item.state = ItemState::Done;
            }
        }

        m_hostRequestInFlight = false;
        m_inFlightKeys.clear();
    }

    void ResolvePendingModulesAndLocalChecksLocked(bool& outRecordHostOffline)
    {
        // 1. 推进 PendingModule 项：收集唯一待加载模块，先挂监听集合再双重检查模块是否已加载
        std::map<std::wstring, std::wstring> pendingModules;
        for (auto& job : m_activeJobs)
        {
            for (auto& item : job->items)
            {
                if (item.state != ItemState::PendingModule)
                {
                    continue;
                }
                if (item.moduleKey.empty() || item.symbol.empty())
                {
                    item.address = nullptr;
                    item.source = ResolvedSymbol::Source::NotFound;
                    item.state = ItemState::Done;
                    continue;
                }
                pendingModules.try_emplace(item.moduleKey, item.rawModule);
            }
        }

        std::map<std::wstring, wil::unique_hmodule> pinnedModules;

        if (!pendingModules.empty())
        {
            if (!m_dllNotificationRegistered)
            {
                if (SUCCEEDED(m_dllNotification.Register(OnDllLoadedThunk, this)))
                {
                    m_dllNotificationRegistered = true;
                }
            }

            {
                const std::lock_guard notifyLock(m_notifyMutex);
                for (const auto& [modKey, rawMod] : pendingModules)
                {
                    (void)rawMod;
                    m_watchingModules.insert(modKey);
                }
            }

            std::vector<std::wstring> newlyLoadedKeys;
            for (const auto& [modKey, rawMod] : pendingModules)
            {
                const auto knownIt = m_knownModulePaths.find(modKey);
                const std::wstring knownPath = (knownIt != m_knownModulePaths.end()) ? knownIt->second : std::wstring{};
                wil::unique_hmodule pinned = TryPinLoadedModule(rawMod, knownPath);
                if (pinned)
                {
                    newlyLoadedKeys.push_back(modKey);
                    pinnedModules.emplace(modKey, std::move(pinned));
                }
            }

            if (!newlyLoadedKeys.empty())
            {
                {
                    const std::lock_guard notifyLock(m_notifyMutex);
                    for (const auto& loadedKey : newlyLoadedKeys)
                    {
                        m_watchingModules.erase(loadedKey);
                    }
                }

                for (auto& job : m_activeJobs)
                {
                    for (auto& item : job->items)
                    {
                        if (item.state == ItemState::PendingModule && pinnedModules.contains(item.moduleKey))
                        {
                            item.state = ItemState::PendingLocalCheck;
                        }
                    }
                }
            }
        }

        // 2. 收集所有处于 PendingLocalCheck 的项，按唯一 moduleKey 合并执行 PE 身份计算、缓存查询与特征码兜底
        std::map<std::wstring, std::vector<OwnedRequirementItem*>> itemsByModule;
        for (auto& job : m_activeJobs)
        {
            for (auto& item : job->items)
            {
                if (item.state == ItemState::PendingLocalCheck)
                {
                    itemsByModule[item.moduleKey].push_back(&item);
                }
            }
        }

        if (itemsByModule.empty())
        {
            return;
        }

        base::pe::SymbolCache cache = LoadSymbolCacheSynchronized();
        std::optional<HostPresence> cachedHostPresence;
        auto getHostPresence = [&]() noexcept -> HostPresence {
            if (!cachedHostPresence.has_value())
            {
                cachedHostPresence = QueryHostPresence();
            }
            return *cachedHostPresence;
        };

        for (auto& [modKey, modItems] : itemsByModule)
        {
            if (IsStopping())
            {
                return;
            }

            wil::unique_hmodule localPinned;
            HMODULE moduleHandle = nullptr;
            const auto pinnedIt = pinnedModules.find(modKey);
            if (pinnedIt != pinnedModules.end())
            {
                moduleHandle = pinnedIt->second.get();
            }
            else
            {
                const auto knownIt = m_knownModulePaths.find(modKey);
                const std::wstring knownPath = (knownIt != m_knownModulePaths.end()) ? knownIt->second : std::wstring{};
                localPinned = TryPinLoadedModule(modItems.front()->rawModule, knownPath);
                moduleHandle = localPinned.get();
            }

            if (moduleHandle == nullptr)
            {
                for (auto* item : modItems)
                {
                    item->address = nullptr;
                    item->source = ResolvedSymbol::Source::NotFound;
                    item->state = ItemState::Done;
                }
                continue;
            }

            const auto pathRes = base::os::GetModulePath(moduleHandle);
            auto peRes = base::pe::PeImage::FromModule(moduleHandle);
            if (pathRes.Failed() || peRes.Failed())
            {
                GP_LOG_ERROR("symbols", "failed to inspect loaded module '{}'", modKey);
                for (auto* item : modItems)
                {
                    item->address = nullptr;
                    item->source = ResolvedSymbol::Source::NotFound;
                    item->state = ItemState::Done;
                }
                continue;
            }

            const base::pe::PeImage& peImage = peRes.Value();
            const std::wstring& modulePath = pathRes.Value();
            const auto idRes = base::pe::ComputeIdentity(peImage, modulePath);
            const std::wstring cacheKey = idRes.Ok() ? idRes.Value().ToCacheKey() : std::wstring{};
            if (cacheKey.empty())
            {
                GP_LOG_ERROR("symbols", "failed to compute module identity for '{}'", modulePath);
                for (auto* item : modItems)
                {
                    item->address = nullptr;
                    item->source = ResolvedSymbol::Source::NotFound;
                    item->state = ItemState::Done;
                }
                continue;
            }

            // 先校验该模块在缓存中的所有命中地址是否均位于可执行节内；任一非法则整块模块缓存判定失效并删除
            for (const auto* item : modItems)
            {
                const auto rvaOpt = cache.Lookup(cacheKey, item->symbol);
                if (rvaOpt.has_value() && *rvaOpt != kNegativeCacheRva && !peImage.IsExecutableRva(*rvaOpt))
                {
                    GP_LOG_WARN("symbols",
                                "cached rva 0x{:08X} for '{}' is outside executable section of '{}': invalidating",
                                *rvaOpt, item->symbol, cacheKey);
                    cache.RemoveModule(cacheKey);
                    InvalidateModuleInCacheSynchronized(cacheKey);
                    break;
                }
            }

            for (auto* item : modItems)
            {
                item->cacheKey = cacheKey;
                const auto rvaOpt = cache.Lookup(cacheKey, item->symbol);
                if (rvaOpt.has_value() && *rvaOpt != kNegativeCacheRva)
                {
                    item->address = reinterpret_cast<void*>(peImage.BaseAddress() + static_cast<uintptr_t>(*rvaOpt));
                    item->source = ResolvedSymbol::Source::Cache;
                    item->state = ItemState::Done;
                    std::erase_if(m_pendingHostRequests, [&](const base::pe::SymbolRequest& req) {
                        return req.cacheKey == cacheKey && req.symbolName == item->symbol;
                    });
                    continue;
                }

                const bool isNegativeCached = rvaOpt.has_value() && (*rvaOpt == kNegativeCacheRva);

                // 缓存未命中：优先尝试特征码唯一兜底
                void* patternAddr = detail::TryMatchPatternFallbacks(peImage, item->fallbacks);
                if (patternAddr != nullptr)
                {
                    item->address = patternAddr;
                    item->source = ResolvedSymbol::Source::Pattern;
                    item->state = ItemState::Done;

                    // 先使用特征码结果不阻塞功能回调，同时在宿主在线时后台发出符号请求以便下次直接命中缓存
                    if (!isNegativeCached && getHostPresence() != HostPresence::OfflineWithSharedState)
                    {
                        AddPendingHostRequest({modulePath, cacheKey, item->symbol});
                    }
                    continue;
                }

                if (isNegativeCached)
                {
                    item->address = nullptr;
                    item->source = ResolvedSymbol::Source::NotFound;
                    item->state = ItemState::Done;
                    continue;
                }

                // 无特征码兜底（或特征码未唯一命中）：若宿主不在线（共享状态 hostPid 为 0）则直接 NotFound 并记录原因
                if (getHostPresence() == HostPresence::OfflineWithSharedState)
                {
                    GP_LOG_WARN("symbols", "host offline (hostPid=0) and no pattern fallback for '{}'", item->symbol);
                    item->address = nullptr;
                    item->source = ResolvedSymbol::Source::NotFound;
                    item->state = ItemState::Done;
                    outRecordHostOffline = true;
                    continue;
                }

                if (!IsValidSymbolRequest({modulePath, cacheKey, item->symbol}))
                {
                    item->address = nullptr;
                    item->source = ResolvedSymbol::Source::NotFound;
                    item->state = ItemState::Done;
                    continue;
                }

                item->state = ItemState::WaitingHost;
                item->inCurrentBatch = false;
                AddPendingHostRequest({modulePath, cacheKey, item->symbol});
            }
        }
    }

    void FailAllWaitingHostItemsLocked(bool& outRecordHostOffline, bool markHostOffline) noexcept
    {
        if (markHostOffline)
        {
            outRecordHostOffline = true;
        }
        m_pendingHostRequests.clear();
        for (auto& job : m_activeJobs)
        {
            for (auto& item : job->items)
            {
                if (item.state == ItemState::WaitingHost && !item.inCurrentBatch)
                {
                    item.address = nullptr;
                    item.source = ResolvedSymbol::Source::NotFound;
                    item.state = ItemState::Done;
                }
            }
        }
    }

    void StartOrAttachHostRequestsLocked(bool& outRecordHostOffline)
    {
        if (m_hostRequestInFlight)
        {
            // 若已有单飞宿主请求正在等待，将请求相同 (cacheKey, symbol) 的后来项直接合并挂靠至当前批次
            for (auto& job : m_activeJobs)
            {
                for (auto& item : job->items)
                {
                    if (item.state == ItemState::WaitingHost && !item.inCurrentBatch)
                    {
                        if (m_inFlightKeys.contains({item.cacheKey, item.symbol}))
                        {
                            item.inCurrentBatch = true;
                        }
                    }
                }
            }

            std::erase_if(m_pendingHostRequests, [this](const base::pe::SymbolRequest& req) {
                return m_inFlightKeys.contains({req.cacheKey, req.symbolName});
            });
            return;
        }

        if (m_pendingHostRequests.empty())
        {
            return;
        }

        if (QueryHostPresence() == HostPresence::OfflineWithSharedState)
        {
            FailAllWaitingHostItemsLocked(outRecordHostOffline, true);
            return;
        }

        if (m_cacheDir.empty() || m_requestFilePath.empty())
        {
            FailAllWaitingHostItemsLocked(outRecordHostOffline, false);
            return;
        }

        const auto dirRes = base::os::EnsureDirectory(m_cacheDir);
        if (dirRes.Failed())
        {
            GP_LOG_ERROR("symbols", "failed to ensure cache directory: hr=0x{:08X}",
                         static_cast<uint32_t>(dirRes.Error()));
            FailAllWaitingHostItemsLocked(outRecordHostOffline, false);
            return;
        }

        if (!m_requestEvent.IsValid())
        {
            auto reqEvt = base::ipc::NamedEvent::Create(m_requestEventName);
            if (reqEvt.Failed())
            {
                GP_LOG_ERROR("symbols", "create request event failed: hr=0x{:08X}",
                             static_cast<uint32_t>(reqEvt.Error()));
                FailAllWaitingHostItemsLocked(outRecordHostOffline, false);
                return;
            }
            m_requestEvent = std::move(reqEvt).Value();
        }

        if (!m_responseEvent.IsValid())
        {
            auto respEvt = base::ipc::NamedEvent::Create(m_responseEventName);
            if (respEvt.Failed())
            {
                GP_LOG_ERROR("symbols", "create response event failed: hr=0x{:08X}",
                             static_cast<uint32_t>(respEvt.Error()));
                FailAllWaitingHostItemsLocked(outRecordHostOffline, false);
                return;
            }
            m_responseEvent = std::move(respEvt).Value();
        }

        // 发送请求前先重置响应事件，防止消费上一轮残留的历史信号
        (void)m_responseEvent.Reset();

        const HRESULT appendHr = base::pe::AppendRequests(m_requestFilePath, m_pendingHostRequests, m_requestMutexName);
        if (FAILED(appendHr))
        {
            GP_LOG_ERROR("symbols", "append symbol requests failed: hr=0x{:08X}", static_cast<uint32_t>(appendHr));
            FailAllWaitingHostItemsLocked(outRecordHostOffline, false);
            return;
        }

        const HRESULT signalHr = m_requestEvent.Set();
        if (FAILED(signalHr))
        {
            GP_LOG_ERROR("symbols", "signal symbol request event failed: hr=0x{:08X}",
                         static_cast<uint32_t>(signalHr));
            FailAllWaitingHostItemsLocked(outRecordHostOffline, false);
            return;
        }

        m_inFlightKeys.clear();
        for (const auto& req : m_pendingHostRequests)
        {
            m_inFlightKeys.insert({req.cacheKey, req.symbolName});
        }
        m_pendingHostRequests.clear();
        m_hostRequestInFlight = true;

        for (auto& job : m_activeJobs)
        {
            for (auto& item : job->items)
            {
                if (item.state == ItemState::WaitingHost && !item.inCurrentBatch)
                {
                    if (m_inFlightKeys.contains({item.cacheKey, item.symbol}))
                    {
                        item.inCurrentBatch = true;
                    }
                }
            }
        }

        const uint32_t clampedTimeoutMs = std::max<uint32_t>(1U, m_options.responseTimeoutMs);
        const int64_t relativeTicks = -static_cast<int64_t>(clampedTimeoutMs) * 10000LL;
        ULARGE_INTEGER uli{};
        uli.QuadPart = static_cast<ULONGLONG>(relativeTicks);
        FILETIME dueTime{uli.LowPart, uli.HighPart};
        ::SetThreadpoolWait(m_hostWait, m_responseEvent.Get(), &dueTime);
    }

    std::vector<std::shared_ptr<ResolveJob>> CollectCompletedJobsLocked()
    {
        std::vector<std::shared_ptr<ResolveJob>> finished;
        auto it = m_activeJobs.begin();
        while (it != m_activeJobs.end())
        {
            if ((*it)->IsAllItemsDone())
            {
                finished.push_back(std::move(*it));
                it = m_activeJobs.erase(it);
            }
            else
            {
                ++it;
            }
        }

        // 若所有模块均已加载，及时清理不再需要等待的模块名集合
        bool anyPendingModules = false;
        for (const auto& job : m_activeJobs)
        {
            for (const auto& item : job->items)
            {
                if (item.state == ItemState::PendingModule)
                {
                    anyPendingModules = true;
                    break;
                }
            }
            if (anyPendingModules)
            {
                break;
            }
        }
        if (!anyPendingModules)
        {
            const std::lock_guard notifyLock(m_notifyMutex);
            m_watchingModules.clear();
        }

        return finished;
    }

    void RunWorkerLoop()
    {
        const std::lock_guard workerLock(m_workerMutex);
        bool recordHostOffline = false;

        for (;;)
        {
            if (IsStopping())
            {
                return;
            }

            std::vector<std::shared_ptr<ResolveJob>> newJobs;
            HostWaitOutcome waitOutcome = HostWaitOutcome::None;
            {
                const std::lock_guard stateLock(m_stateMutex);
                newJobs = std::move(m_incomingJobs);
                m_incomingJobs.clear();
                waitOutcome = std::exchange(m_hostWaitOutcome, HostWaitOutcome::None);
            }

            std::vector<LoadedDllEvent> dllEvents;
            {
                const std::lock_guard notifyLock(m_notifyMutex);
                dllEvents = std::move(m_loadedEvents);
                m_loadedEvents.clear();
            }

            for (auto& evt : dllEvents)
            {
                if (!evt.baseKey.empty() && !evt.fullPath.empty())
                {
                    m_knownModulePaths[evt.baseKey] = std::move(evt.fullPath);
                }
            }

            for (auto& job : newJobs)
            {
                m_activeJobs.push_back(std::move(job));
            }

            if (waitOutcome != HostWaitOutcome::None)
            {
                CompleteHostBatchLocked(waitOutcome);
                // 若上一批等待期间积压了下一批尚未发出的 WaitingHost 项，先对其尝试重查最新缓存（转回 PendingLocalCheck）
                if (!m_hostRequestInFlight)
                {
                    for (auto& job : m_activeJobs)
                    {
                        for (auto& item : job->items)
                        {
                            if (item.state == ItemState::WaitingHost && !item.inCurrentBatch)
                            {
                                item.state = ItemState::PendingLocalCheck;
                            }
                        }
                    }
                }
            }

            ResolvePendingModulesAndLocalChecksLocked(recordHostOffline);

            // 发送宿主请求前再检查一次在磁盘缓存读取期间是否到达了并发请求，将其一并吸收进同一批次合并请求
            if (HasPendingInputs())
            {
                continue;
            }

            StartOrAttachHostRequestsLocked(recordHostOffline);

            auto finished = CollectCompletedJobsLocked();
            if (!finished.empty() || recordHostOffline)
            {
                const bool shouldRecord = std::exchange(recordHostOffline, false);
                DispatchCompletedJobs("symbols.complete", std::move(finished), shouldRecord);
            }

            if (!HasPendingInputs())
            {
                break;
            }
        }
    }
};

SymbolResolver::SymbolResolver(runtime::EngineThread& engineThread, SymbolResolverOptions options)
    : m_impl(std::make_shared<Impl>(engineThread, std::move(options)))
{
}

SymbolResolver::~SymbolResolver() noexcept
{
    if (m_impl)
    {
        m_impl->Shutdown();
    }
}

void SymbolResolver::ResolveAsync(std::string_view requester, std::span<const SymbolRequirement> requirements,
                                  std::function<void(std::span<const ResolvedSymbol>)> onDone) noexcept
{
    if (!m_impl || !onDone)
    {
        return;
    }

    try
    {
        auto job = std::make_shared<ResolveJob>();
        job->requester.assign(requester);
        job->onDone = std::move(onDone);
        job->items.reserve(requirements.size());

        for (const auto& req : requirements)
        {
            OwnedRequirementItem owned;
            owned.rawModule.assign(base::core::Trim(req.module));
            owned.moduleKey = NormalizeModuleKey(owned.rawModule);
            owned.symbol.assign(req.symbol);
            owned.decorated = req.decorated;
            owned.optional = req.optional;
            owned.fallbacks.reserve(req.fallbacks.size());
            for (const auto& fb : req.fallbacks)
            {
                owned.fallbacks.push_back({fb.machine, std::string(fb.pattern), fb.offset, fb.resolve});
            }
            job->items.push_back(std::move(owned));
        }

        m_impl->EnqueueJob(std::move(job));
    }
    catch (...)
    {
        GP_LOG_ERROR("symbols", "ResolveAsync failed due to out-of-memory for '{}'", requester);
    }
}

} // namespace gp::engine::symbols
