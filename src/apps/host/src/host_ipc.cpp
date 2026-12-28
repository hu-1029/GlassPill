#include "host_ipc.h"

#include <gp/base/log/log.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/protocol.h>
#include <gp/version.h>

#include <wil/resource.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string>
#include <utility>

namespace gp::apps::host
{

namespace
{

namespace ipc = gp::contracts::ipc;
using SharedStateSection = gp::base::ipc::SharedSection<gp::contracts::ipc::SharedStateV1>;

bool CanRebuildSharedState(const std::wstring& name) noexcept
{
    wil::unique_handle mapping(::OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str()));
    if (!mapping)
    {
        return ::GetLastError() == ERROR_FILE_NOT_FOUND;
    }

    wil::unique_mapview_ptr<void> view(
        ::MapViewOfFile(mapping.get(), FILE_MAP_READ, 0U, 0U, sizeof(gp::base::ipc::SharedHeader)));
    const auto* header = static_cast<const gp::base::ipc::SharedHeader*>(view.get());
    return header != nullptr && header->magic == gp::contracts::ipc::kSharedStateMagic &&
           gp::contracts::ipc::NegotiateProtocolVersion(gp::contracts::ipc::kSharedStateVersion, header->version) ==
               gp::contracts::ipc::VersionNegotiationAction::RebuildSharedState;
}

template <class T> void StoreRelaxed(T& destination, T value) noexcept
{
    static_assert(std::atomic_ref<T>::is_always_lock_free);
    std::atomic_ref<T>(destination).store(value, std::memory_order_relaxed);
}

gp::Result<SharedStateSection> OpenState(const std::wstring& name) noexcept
{
    auto state = SharedStateSection::CreateOrOpen(name, ipc::kSharedStateMagic, ipc::kSharedStateVersion);
    if (state.Error() == HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH) && CanRebuildSharedState(name))
    {
        return SharedStateSection::CreateOrOpen(name, ipc::kSharedStateMagic, ipc::kSharedStateVersion);
    }
    return state;
}

uint64_t Publish(ipc::HostSection& host, uint32_t pid, ipc::HostCommand command, uint32_t conflictFlags) noexcept
{
    std::atomic_ref<uint64_t> sequence(host.commandSeq);
    const uint64_t odd = sequence.load(std::memory_order_relaxed) | 1ULL;
    sequence.store(odd, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acq_rel);

    StoreRelaxed(host.hostPid, pid);
    StoreRelaxed(host.hostVersion[0], pid == 0U ? 0U : static_cast<uint32_t>(GP_VERSION_MAJOR));
    StoreRelaxed(host.hostVersion[1], pid == 0U ? 0U : static_cast<uint32_t>(GP_VERSION_MINOR));
    StoreRelaxed(host.hostVersion[2], pid == 0U ? 0U : static_cast<uint32_t>(GP_VERSION_PATCH));
    StoreRelaxed(host.hostVersion[3], pid == 0U ? 0U : static_cast<uint32_t>(GP_VERSION_BUILD));
    StoreRelaxed(host.command, command);
    StoreRelaxed(host.conflictFlags, conflictFlags);

    for (auto& word : host.reserved)
    {
        StoreRelaxed(word, 0U);
    }
    sequence.store(odd + 1ULL, std::memory_order_release);
    return odd + 1ULL;
}

template <class T> T Load(T& field) noexcept
{
    static_assert(std::atomic_ref<T>::is_always_lock_free);
    return std::atomic_ref<T>(field).load(std::memory_order_relaxed);
}

template <class T, size_t N> void ReadArray(T (&out)[N], T (&in)[N]) noexcept
{
    for (size_t i = 0; i < N; ++i)
    {
        out[i] = Load(in[i]);
    }
}

HRESULT SendAndWait(ipc::HostCommand action, std::wstring_view sharedStateName, std::wstring_view commandEventName,
                    DWORD timeoutMs) noexcept
{
    auto command = gp::base::ipc::NamedEvent::Open(commandEventName.empty() ? gp::contracts::ids::kEngineCommandEvent
                                                                            : commandEventName);
    if (!command)
    {
        return command.Error() == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? S_FALSE : command.Error();
    }
    auto section = SharedStateSection::OpenExisting(sharedStateName.empty() ? gp::contracts::ids::kSharedStateName
                                                                            : sharedStateName,
                                                    ipc::kSharedStateMagic, ipc::kSharedStateVersion);
    if (!section)
    {
        return section.Error();
    }
    auto& state = *section.Value().Get();
    const auto request = Publish(state.host, 0U, action, ipc::kConflictNone);
    const HRESULT hr = command.Value().Set();
    if (FAILED(hr))
    {
        return hr;
    }

    // 仅一次性命令行进程限时等待，不消费其他观察者的自动复位事件。
    const auto started = ::GetTickCount64();
    const std::atomic_ref<uint64_t> sequence(state.engine.statusSeq);
    for (;;)
    {
        const auto before = sequence.load(std::memory_order_acquire);
        const auto ack = Load(state.engine.commandAckSeq);
        const auto status = Load(state.engine.status);
        const auto error = Load(state.engine.lastError);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (ipc::IsSeqSnapshotConsistent(before, sequence.load(std::memory_order_relaxed)) && ack == request)
        {
            if (status == ipc::EngineStatus::Faulted)
            {
                return FAILED(error) ? error : E_FAIL;
            }
            if (action == ipc::HostCommand::UnloadForUpgrade && error == E_INVALIDARG)
            {
                return error;
            }
            if (action == ipc::HostCommand::StopAllFeatures || status == ipc::EngineStatus::NotLoaded)
            {
                return FAILED(error) ? error : S_OK;
            }
        }
        if (::GetTickCount64() - started >= timeoutMs)
        {
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        }
        ::Sleep(10);
    }
}
} // namespace

HRESULT UnloadCurrentEngine(std::wstring_view sharedStateName, std::wstring_view commandEventName,
                            DWORD timeoutMs) noexcept
{
    return SendAndWait(ipc::HostCommand::UnloadEngine, sharedStateName, commandEventName, timeoutMs);
}

HRESULT StopAndUnloadEngine(std::wstring_view sharedStateName, std::wstring_view commandEventName, DWORD timeoutMs,
                            bool upgrade) noexcept
{
    const auto stopped = SendAndWait(ipc::HostCommand::StopAllFeatures, sharedStateName, commandEventName, timeoutMs);
    // 最终卸载会再次停用全部功能。即使第一步超时也要尝试释放服务，以最终回执为准。
    if (stopped == S_FALSE)
    {
        return S_FALSE;
    }
    if (upgrade)
    {
        const HRESULT hr =
            SendAndWait(ipc::HostCommand::UnloadForUpgrade, sharedStateName, commandEventName, timeoutMs);
        // 不支持交接的旧引擎对未知命令返回 E_INVALIDARG，沿用原卸载协议。
        if (hr != E_INVALIDARG)
        {
            return hr;
        }
    }
    return UnloadCurrentEngine(sharedStateName, commandEventName, timeoutMs);
}

HostIpc::~HostIpc() noexcept
{
    if (m_state.IsValid())
    {
        // 不能将序号归零，否则重启后的命令可能小于引擎已确认的序号。
        Publish(m_state.Get()->host, 0U, ipc::HostCommand::None, ipc::kConflictNone);
    }
}

HRESULT HostIpc::Open(std::wstring_view sharedStateName, std::wstring_view statusEventName) noexcept
try
{
    auto state =
        OpenState(std::wstring(sharedStateName.empty() ? gp::contracts::ids::kSharedStateName : sharedStateName));
    if (!state)
    {
        return state.Error();
    }
    auto status = gp::base::ipc::NamedEvent::Create(statusEventName.empty() ? gp::contracts::ids::kEngineStatusEvent
                                                                            : statusEventName);
    if (!status)
    {
        return status.Error();
    }
    m_state = std::move(state).Value();
    m_status = std::move(status).Value();
    Publish(m_state.Get()->host, ::GetCurrentProcessId(), ipc::HostCommand::None, m_conflictFlags);
    return S_OK;
}
catch (...)
{
    return E_OUTOFMEMORY;
}

namespace
{
bool ReadEngineSection(ipc::EngineSection& in, ipc::EngineSection& snapshot) noexcept
{
    const std::atomic_ref<uint64_t> sequence(in.statusSeq);
    for (uint32_t attempt = 0; attempt < ipc::kSeqLockMaxReadRetries; ++attempt)
    {
        const auto before = sequence.load(std::memory_order_acquire);
        if (!ipc::IsSeqWriteInProgress(before))
        {
            ipc::EngineSection out{};
            out.statusSeq = before;
            out.enginePid = Load(in.enginePid);
            ReadArray(out.engineVersion, in.engineVersion);
            out.status = Load(in.status);
            out.safeModeReason = Load(in.safeModeReason);
            out.loadPath = Load(in.loadPath);
            out.commandAckSeq = Load(in.commandAckSeq);
            out.lastError = Load(in.lastError);
            ReadArray(out.lastErrorSource, in.lastErrorSource);
            out.featureCount = std::min(Load(in.featureCount), static_cast<uint32_t>(ipc::kMaxFeatureSlots));
            for (size_t i = 0; i < out.featureCount; ++i)
            {
                ReadArray(out.features[i].id, in.features[i].id);
                out.features[i].status = Load(in.features[i].status);
                out.features[i].lastError = Load(in.features[i].lastError);
            }
            ReadArray(out.reserved, in.reserved);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (ipc::IsSeqSnapshotConsistent(before, sequence.load(std::memory_order_relaxed)))
            {
                snapshot = out;
                return true;
            }
        }
        YieldProcessor();
    }
    return false;
}

} // namespace

bool HostIpc::ReadEngine(ipc::EngineSection& snapshot) noexcept
{
    return m_state.IsValid() && ReadEngineSection(m_state.Get()->engine, snapshot);
}

void DiagnosticRequest::Begin(std::wstring_view sharedStateName, std::wstring_view commandEventName) noexcept
{
    auto section =
        SharedStateSection::OpenExisting(sharedStateName.empty() ? contracts::ids::kSharedStateName : sharedStateName,
                                         ipc::kSharedStateMagic, ipc::kSharedStateVersion);
    if (!section)
        return;
    mapping = std::move(section).Value();
    auto& state = *mapping.Get();
    if (!ReadEngineSection(state.engine, engine))
        return;
    // 仅命令发布者（宿主主线程）调用，导出保留上一次错误与冲突信息。
    host = state.host;
    available = true;
    if (!engine.enginePid || engine.status == ipc::EngineStatus::NotLoaded ||
        engine.status == ipc::EngineStatus::Stopping || engine.status == ipc::EngineStatus::Faulted)
        return;
    auto event =
        base::ipc::NamedEvent::Open(commandEventName.empty() ? contracts::ids::kEngineCommandEvent : commandEventName);
    if (!event)
        return;
    started = ::GetTickCount64();
    const auto request = Publish(state.host, host.hostPid, ipc::HostCommand::DumpDiagnostics, host.conflictFlags);
    if (SUCCEEDED(event.Value().Set()))
        sequence = request;
}

HRESULT DiagnosticRequest::Wait(DWORD timeoutMs) noexcept
{
    if (!sequence)
        return S_FALSE;
    for (;;)
    {
        ipc::EngineSection current{};
        if (ReadEngineSection(mapping.Get()->engine, current))
        {
            if (current.enginePid != engine.enginePid || current.commandAckSeq > sequence)
                return E_ABORT;
            if (current.commandAckSeq == sequence)
                return current.lastError;
        }
        const auto elapsed = ::GetTickCount64() - started;
        if (elapsed >= timeoutMs)
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        ::Sleep(std::min(10UL, timeoutMs - static_cast<DWORD>(elapsed)));
    }
}

void HostIpc::PublishConflicts(uint32_t conflictFlags) noexcept
{
    m_conflictFlags = conflictFlags;
    if (m_state.IsValid())
    {
        (void)Publish(m_state.Get()->host, ::GetCurrentProcessId(), ipc::HostCommand::None, m_conflictFlags);
    }
}

HRESULT SendHostCommand(gp::contracts::ipc::HostCommand command, std::wstring_view sharedStateName,
                        std::wstring_view commandEventName, bool resident) noexcept
{
    try
    {
        const std::wstring stateName = sharedStateName.empty() ? std::wstring(gp::contracts::ids::kSharedStateName)
                                                               : std::wstring(sharedStateName);
        const std::wstring eventName = commandEventName.empty() ? std::wstring(gp::contracts::ids::kEngineCommandEvent)
                                                                : std::wstring(commandEventName);

        auto sectionRes = OpenState(stateName);
        if (sectionRes.Failed())
        {
            GP_LOG_WARN("host", "failed to open shared state '{}' for command {}: 0x{:08X}", stateName,
                        static_cast<uint32_t>(command), static_cast<DWORD>(sectionRes.Error()));
            return sectionRes.Error();
        }

        auto eventRes = gp::base::ipc::NamedEvent::Create(eventName);
        if (eventRes.Failed())
        {
            GP_LOG_WARN("host", "failed to open command event '{}': 0x{:08X}", eventName,
                        static_cast<DWORD>(eventRes.Error()));
            return eventRes.Error();
        }

        auto& host = sectionRes.Value().Get()->host;
        const uint32_t conflictFlags = resident ? Load(host.conflictFlags) : ipc::kConflictNone;
        const auto sequence = Publish(host, resident ? ::GetCurrentProcessId() : 0U, command, conflictFlags);
        const HRESULT setHr = eventRes.Value().Set();
        if (FAILED(setHr))
        {
            GP_LOG_WARN("host", "failed to signal command event '{}': 0x{:08X}", eventName, static_cast<DWORD>(setHr));
            return setHr;
        }

        GP_LOG_INFO("host", "dispatched engine command {} (seq={})", static_cast<uint32_t>(command), sequence);
        return S_OK;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

} // namespace gp::apps::host
