#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/log/log.h>
#include <gp/base/os/paths.h>
#include <gp/base/pe/module_identity.h>
#include <gp/base/pe/pe_image.h>
#include <gp/base/pe/symbol_cache.h>
#include <gp/base/pe/symbol_request.h>
#include <gp/services/symbol_resolver/pdb_downloader.h>
#include <gp/services/symbol_resolver/pdb_parser.h>
#include <gp/services/symbol_resolver/request_processor.h>

#include <atomic>
#include <mutex>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

namespace gp::services::symbol_resolver
{
namespace
{

constexpr DWORD kCacheLockTimeoutMs = 5000U;

std::wstring MakePrefixedKernelObjectName(std::wstring_view prefix, std::wstring_view baseName)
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

bool IsNonEmptyValidWide(std::wstring_view text) noexcept
{
    return !base::core::Trim(text).empty() && text.find(L'\0') == std::wstring_view::npos;
}

HRESULT EnsureParentDirectoryExists(std::wstring_view filePath) noexcept
{
    const size_t sepPos = filePath.find_last_of(L"\\/");
    if (sepPos == std::wstring_view::npos || sepPos == 0U)
    {
        return S_OK;
    }
    const auto dirRes = base::os::EnsureDirectory(filePath.substr(0U, sepPos));
    return dirRes.Ok() ? S_OK : dirRes.Error();
}

bool IsSameSymbolRequest(const base::pe::SymbolRequest& lhs, const base::pe::SymbolRequest& rhs) noexcept
{
    return lhs.symbolName == rhs.symbolName && lhs.cacheKey == rhs.cacheKey &&
           base::core::EqualsIgnoreCase(lhs.modulePath, rhs.modulePath);
}

bool ContainsRequest(const std::vector<base::pe::SymbolRequest>& list,
                     const base::pe::SymbolRequest& candidate) noexcept
{
    for (const auto& item : list)
    {
        if (IsSameSymbolRequest(item, candidate))
        {
            return true;
        }
    }
    return false;
}

struct ModuleRequestGroup
{
    std::wstring modulePath;
    std::wstring cacheKey;
    std::vector<std::string> symbols;
};

struct ResolvedCacheRecord
{
    std::wstring cacheKey;
    std::string symbolName;
    uint32_t rva = kSymbolNotFoundRva;
};

std::vector<ModuleRequestGroup> GroupRequestsByModule(const std::vector<base::pe::SymbolRequest>& requests)
{
    std::vector<ModuleRequestGroup> groups;
    for (const auto& req : requests)
    {
        ModuleRequestGroup* targetGroup = nullptr;
        for (auto& existing : groups)
        {
            if (existing.cacheKey == req.cacheKey && base::core::EqualsIgnoreCase(existing.modulePath, req.modulePath))
            {
                targetGroup = &existing;
                break;
            }
        }

        if (targetGroup == nullptr)
        {
            ModuleRequestGroup created;
            created.modulePath = req.modulePath;
            created.cacheKey = req.cacheKey;
            groups.push_back(std::move(created));
            targetGroup = &groups.back();
        }

        bool symbolExists = false;
        for (const auto& existingSym : targetGroup->symbols)
        {
            if (existingSym == req.symbolName)
            {
                symbolExists = true;
                break;
            }
        }
        if (!symbolExists)
        {
            targetGroup->symbols.push_back(req.symbolName);
        }
    }
    return groups;
}

} // namespace

ProcessorEventNames ProcessorEventNames::WithPrefix(std::wstring_view objectNamePrefix) noexcept
{
    try
    {
        ProcessorEventNames names;
        names.requestEventName = MakePrefixedKernelObjectName(objectNamePrefix, contracts::ids::kSymbolRequestEvent);
        names.responseEventName = MakePrefixedKernelObjectName(objectNamePrefix, contracts::ids::kSymbolResponseEvent);
        names.requestMutexName = MakePrefixedKernelObjectName(objectNamePrefix, contracts::ids::kSymbolRequestMutex);
        names.cacheMutexName = MakePrefixedKernelObjectName(objectNamePrefix, contracts::ids::kSymbolCacheMutex);
        return names;
    }
    catch (...)
    {
        return {};
    }
}

struct RequestProcessor::Impl
{
    ProcessorPaths paths;
    ProcessorEventNames events;
    base::ipc::NamedEvent requestEvent;
    base::ipc::NamedEvent responseEvent;

    std::stop_source stopSource;
    std::stop_token stopToken;
    std::atomic<bool> running{false};

    std::mutex waitArmMutex;
    bool stopping = false;
    PTP_WAIT tpWait = nullptr;
    PTP_WORK tpWork = nullptr;

    std::mutex workerMutex;

    ~Impl() noexcept
    {
        Stop();
    }

    HRESULT Start(ProcessorPaths inPaths, ProcessorEventNames inEvents) noexcept
    {
        if (!IsNonEmptyValidWide(inPaths.requestFilePath) || !IsNonEmptyValidWide(inPaths.cacheFilePath) ||
            !IsNonEmptyValidWide(inPaths.localSymbolStore) || !IsNonEmptyValidWide(inEvents.requestEventName) ||
            !IsNonEmptyValidWide(inEvents.responseEventName))
        {
            return E_INVALIDARG;
        }
        if (inEvents.requestMutexName.find(L'\0') != std::wstring::npos ||
            inEvents.cacheMutexName.find(L'\0') != std::wstring::npos)
        {
            return E_INVALIDARG;
        }

        HRESULT hr = EnsureParentDirectoryExists(inPaths.requestFilePath);
        if (FAILED(hr))
        {
            return hr;
        }
        hr = EnsureParentDirectoryExists(inPaths.cacheFilePath);
        if (FAILED(hr))
        {
            return hr;
        }
        const auto storeDirRes = base::os::EnsureDirectory(inPaths.localSymbolStore);
        if (storeDirRes.Failed())
        {
            return storeDirRes.Error();
        }

        auto reqEvtRes = base::ipc::NamedEvent::Create(inEvents.requestEventName, false, false);
        if (reqEvtRes.Failed())
        {
            return reqEvtRes.Error();
        }
        auto respEvtRes = base::ipc::NamedEvent::Create(inEvents.responseEventName, false, false);
        if (respEvtRes.Failed())
        {
            return respEvtRes.Error();
        }

        try
        {
            paths = std::move(inPaths);
            events = std::move(inEvents);
            requestEvent = std::move(reqEvtRes).Value();
            responseEvent = std::move(respEvtRes).Value();
            stopSource = std::stop_source{};
            stopToken = stopSource.get_token();
            stopping = false;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }

        tpWork = ::CreateThreadpoolWork(&OnWorkCallback, this, nullptr);
        if (tpWork == nullptr)
        {
            return base::core::HResultFromLastError();
        }

        tpWait = ::CreateThreadpoolWait(&OnWaitCallback, this, nullptr);
        if (tpWait == nullptr)
        {
            const HRESULT errHr = base::core::HResultFromLastError();
            ::CloseThreadpoolWork(tpWork);
            tpWork = nullptr;
            return errHr;
        }

        running.store(true, std::memory_order_release);

        {
            const std::lock_guard armLock(waitArmMutex);
            ::SetThreadpoolWait(tpWait, requestEvent.Get(), nullptr);
        }

        // 先布防事件再检查积压，之后到达的请求由事件唤醒。仅在明确没有队列文件时省去空任务。
        const auto attributes = ::GetFileAttributesW(paths.requestFilePath.c_str());
        const auto error = attributes == INVALID_FILE_ATTRIBUTES ? ::GetLastError() : ERROR_SUCCESS;
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
        {
            ::SubmitThreadpoolWork(tpWork);
        }
        GP_LOG_INFO("symbol_resolver", "RequestProcessor started (store='{}')", paths.localSymbolStore);
        return S_OK;
    }

    void Stop() noexcept
    {
        bool shouldStop = false;
        {
            const std::lock_guard armLock(waitArmMutex);
            if (!stopping)
            {
                stopping = true;
                shouldStop = true;
                (void)stopSource.request_stop();
                if (tpWait != nullptr)
                {
                    ::SetThreadpoolWait(tpWait, nullptr, nullptr);
                }
            }
        }

        if (!shouldStop && tpWait == nullptr && tpWork == nullptr)
        {
            return;
        }

        if (tpWait != nullptr)
        {
            ::WaitForThreadpoolWaitCallbacks(tpWait, TRUE);
            ::CloseThreadpoolWait(tpWait);
            tpWait = nullptr;
        }

        if (tpWork != nullptr)
        {
            ::WaitForThreadpoolWorkCallbacks(tpWork, TRUE);
            ::CloseThreadpoolWork(tpWork);
            tpWork = nullptr;
        }

        requestEvent.Close();
        responseEvent.Close();
        running.store(false, std::memory_order_release);
    }

    static void CALLBACK OnWaitCallback(PTP_CALLBACK_INSTANCE, void* context, PTP_WAIT wait, TP_WAIT_RESULT) noexcept
    {
        auto* self = static_cast<Impl*>(context);
        if (self == nullptr)
        {
            return;
        }

        bool armed = false;
        {
            const std::lock_guard armLock(self->waitArmMutex);
            if (!self->stopping && wait != nullptr && self->requestEvent.IsValid())
            {
                ::SetThreadpoolWait(wait, self->requestEvent.Get(), nullptr);
                armed = true;
            }
        }

        if (armed && self->tpWork != nullptr)
        {
            ::SubmitThreadpoolWork(self->tpWork);
        }
    }

    static void CALLBACK OnWorkCallback(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) noexcept
    {
        auto* self = static_cast<Impl*>(context);
        if (self == nullptr || self->stopToken.stop_requested())
        {
            return;
        }
        self->ProcessPendingRequests();
    }

    HRESULT MergeAndSaveSymbolCache(const std::vector<ResolvedCacheRecord>& records) noexcept
    {
        if (records.empty())
        {
            return S_OK;
        }

        base::ipc::NamedMutex cacheMutex;
        bool mutexLocked = false;
        if (!events.cacheMutexName.empty())
        {
            auto mutexRes = base::ipc::NamedMutex::Create(events.cacheMutexName);
            if (mutexRes.Failed())
            {
                GP_LOG_WARN("symbol_resolver", "open cache mutex failed: hr=0x{:08X}",
                            static_cast<uint32_t>(mutexRes.Error()));
                return mutexRes.Error();
            }
            cacheMutex = std::move(mutexRes).Value();
            const auto waitRes = cacheMutex.Lock(kCacheLockTimeoutMs);
            if (waitRes != base::ipc::WaitResult::Signaled && waitRes != base::ipc::WaitResult::Abandoned)
            {
                GP_LOG_WARN("symbol_resolver", "lock cache mutex timed out");
                return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
            }
            mutexLocked = true;
        }

        const auto unlockGuard = base::core::MakeScopeExit([&]() noexcept {
            if (mutexLocked)
            {
                (void)cacheMutex.Unlock();
            }
        });

        base::pe::SymbolCache cache = base::pe::SymbolCache::Load(paths.cacheFilePath);
        for (const auto& rec : records)
        {
            const HRESULT insHr = cache.Insert(rec.cacheKey, rec.symbolName, rec.rva);
            if (FAILED(insHr))
            {
                GP_LOG_WARN("symbol_resolver", "failed to insert cache record '{}' for '{}': hr=0x{:08X}",
                            rec.symbolName, rec.cacheKey, static_cast<uint32_t>(insHr));
            }
        }

        // 已在上方持有跨进程命名互斥体完成原子读-改-写，故此处传入空 mutexName 避免重复打开
        return cache.Save(paths.cacheFilePath);
    }

    void FinalizeRequestQueue(const std::vector<base::pe::SymbolRequest>& batch, bool& outHasRemaining) noexcept
    {
        outHasRemaining = false;

        base::ipc::NamedMutex requestMutex;
        bool mutexLocked = false;
        if (!events.requestMutexName.empty())
        {
            auto mutexRes = base::ipc::NamedMutex::Create(events.requestMutexName);
            if (mutexRes.Ok())
            {
                requestMutex = std::move(mutexRes).Value();
                const auto waitRes = requestMutex.Lock(kCacheLockTimeoutMs);
                if (waitRes == base::ipc::WaitResult::Signaled || waitRes == base::ipc::WaitResult::Abandoned)
                {
                    mutexLocked = true;
                }
                else
                {
                    GP_LOG_WARN("symbol_resolver", "lock request mutex timed out");
                }
            }
            else
            {
                GP_LOG_WARN("symbol_resolver", "open request mutex failed: hr=0x{:08X}",
                            static_cast<uint32_t>(mutexRes.Error()));
            }
        }

        const auto unlockGuard = base::core::MakeScopeExit([&]() noexcept {
            if (mutexLocked)
            {
                (void)requestMutex.Unlock();
            }
        });

        std::wstring_view innerMutex = events.requestMutexName;
        if (mutexLocked)
        {
            innerMutex = {};
        }

        std::vector<base::pe::SymbolRequest> newlyArrived;
        auto latestReqRes = base::pe::ReadRequests(paths.requestFilePath, innerMutex);
        if (latestReqRes.Ok())
        {
            for (const auto& item : latestReqRes.Value())
            {
                if (!ContainsRequest(batch, item))
                {
                    try
                    {
                        newlyArrived.push_back(item);
                    }
                    catch (...)
                    {
                    }
                }
            }
        }

        const HRESULT clearHr = base::pe::ClearRequests(paths.requestFilePath, innerMutex);
        if (FAILED(clearHr))
        {
            GP_LOG_WARN("symbol_resolver", "ClearRequests failed: hr=0x{:08X}", static_cast<uint32_t>(clearHr));
        }

        if (!newlyArrived.empty())
        {
            if (SUCCEEDED(base::pe::AppendRequests(paths.requestFilePath, newlyArrived, innerMutex)))
            {
                outHasRemaining = true;
            }
        }
    }

    void ProcessPendingRequests() noexcept
    {
        const std::lock_guard workerLock(workerMutex);

        while (!stopToken.stop_requested())
        {
            auto readRes = base::pe::ReadRequests(paths.requestFilePath, events.requestMutexName);
            if (readRes.Failed())
            {
                GP_LOG_WARN("symbol_resolver", "ReadRequests failed: hr=0x{:08X}",
                            static_cast<uint32_t>(readRes.Error()));
                if (readRes.Error() == HRESULT_FROM_WIN32(ERROR_INVALID_DATA))
                {
                    (void)base::pe::ClearRequests(paths.requestFilePath, events.requestMutexName);
                    (void)responseEvent.Set();
                }
                return;
            }

            const std::vector<base::pe::SymbolRequest>& batch = readRes.Value();
            if (batch.empty())
            {
                return;
            }

            std::vector<ModuleRequestGroup> groups;
            std::vector<ResolvedCacheRecord> cacheRecords;
            try
            {
                groups = GroupRequestsByModule(batch);
                cacheRecords.reserve(batch.size());
            }
            catch (...)
            {
                GP_LOG_ERROR("symbol_resolver", "out of memory while grouping symbol requests");
                return;
            }

            for (const auto& group : groups)
            {
                if (stopToken.stop_requested())
                {
                    return;
                }

                auto peRes = base::pe::PeImage::FromFile(group.modulePath);
                if (peRes.Failed())
                {
                    GP_LOG_WARN("symbol_resolver", "skipping module '{}': failed to open PE (hr=0x{:08X})",
                                group.modulePath, static_cast<uint32_t>(peRes.Error()));
                    continue;
                }

                auto idRes = base::pe::ComputeIdentity(peRes.Value(), group.modulePath);
                if (idRes.Failed())
                {
                    GP_LOG_WARN("symbol_resolver", "skipping module '{}': ComputeIdentity failed (hr=0x{:08X})",
                                group.modulePath, static_cast<uint32_t>(idRes.Error()));
                    continue;
                }

                const base::pe::ModuleIdentity& identity = idRes.Value();
                const std::wstring actualCacheKey = identity.ToCacheKey();
                if (actualCacheKey.empty() || actualCacheKey != group.cacheKey)
                {
                    GP_LOG_WARN("symbol_resolver",
                                "skipping module '{}': cacheKey mismatch (requested='{}', actual='{}')",
                                group.modulePath, group.cacheKey, actualCacheKey);
                    continue;
                }

                DownloadOptions dlOpts{};
                dlOpts.symbolServer = paths.symbolServer;
                dlOpts.localStore = paths.localSymbolStore;
                dlOpts.timeoutMs = paths.downloadTimeoutMs;

                auto pdbPathRes = DownloadPdb(identity, dlOpts, stopToken);
                if (stopToken.stop_requested() || pdbPathRes.Error() == HRESULT_FROM_WIN32(ERROR_CANCELLED))
                {
                    return;
                }
                if (pdbPathRes.Failed())
                {
                    GP_LOG_WARN("symbol_resolver", "DownloadPdb failed for '{}': hr=0x{:08X}", group.modulePath,
                                static_cast<uint32_t>(pdbPathRes.Error()));
                    continue;
                }

                PdbParser parser;
                const HRESULT openHr = parser.Open(pdbPathRes.Value(), identity);
                if (FAILED(openHr))
                {
                    GP_LOG_WARN("symbol_resolver", "PdbParser::Open failed for '{}': hr=0x{:08X}", pdbPathRes.Value(),
                                static_cast<uint32_t>(openHr));
                    continue;
                }

                for (const auto& symbolName : group.symbols)
                {
                    if (stopToken.stop_requested())
                    {
                        return;
                    }

                    const bool isPrimaryDecorated = symbolName.starts_with('?') || symbolName.starts_with('@');
                    gp::Result<uint32_t> rvaRes = parser.FindRva(symbolName, isPrimaryDecorated);
                    if (rvaRes.Failed() && !isPrimaryDecorated)
                    {
                        rvaRes = parser.FindRva(symbolName, true);
                    }

                    const uint32_t resolvedRva = rvaRes.Ok() ? rvaRes.Value() : kSymbolNotFoundRva;
                    try
                    {
                        cacheRecords.push_back({actualCacheKey, symbolName, resolvedRva});
                    }
                    catch (...)
                    {
                        return;
                    }
                }
            }

            if (stopToken.stop_requested())
            {
                return;
            }

            const HRESULT saveHr = MergeAndSaveSymbolCache(cacheRecords);
            if (FAILED(saveHr))
            {
                GP_LOG_ERROR("symbol_resolver", "failed to save SymbolCache: hr=0x{:08X}",
                             static_cast<uint32_t>(saveHr));
            }

            // 在同一把跨进程请求互斥体保护下检查新追加请求、清空已处理项并回写增量
            bool hasRemainingRequests = false;
            FinalizeRequestQueue(batch, hasRemainingRequests);

            const HRESULT signalHr = responseEvent.Set();
            if (FAILED(signalHr))
            {
                GP_LOG_WARN("symbol_resolver", "signal response event failed: hr=0x{:08X}",
                            static_cast<uint32_t>(signalHr));
            }

            if (!hasRemainingRequests)
            {
                return;
            }
        }
    }
};

RequestProcessor::RequestProcessor() noexcept = default;

RequestProcessor::~RequestProcessor() noexcept
{
    Stop();
}

HRESULT RequestProcessor::Start(ProcessorPaths paths, ProcessorEventNames eventNames) noexcept
{
    if (IsRunning())
    {
        return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    }

    std::unique_ptr<Impl> nextImpl;
    try
    {
        nextImpl = std::make_unique<Impl>();
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    const HRESULT hr = nextImpl->Start(std::move(paths), std::move(eventNames));
    if (FAILED(hr))
    {
        return hr;
    }

    m_impl = std::move(nextImpl);
    return S_OK;
}

void RequestProcessor::Stop() noexcept
{
    if (m_impl)
    {
        m_impl->Stop();
        m_impl.reset();
    }
}

bool RequestProcessor::IsRunning() const noexcept
{
    return m_impl != nullptr && m_impl->running.load(std::memory_order_acquire);
}

} // namespace gp::services::symbol_resolver
