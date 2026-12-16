#include <gp/base/ipc/named_objects.h>
#include <gp/base/ipc/shared_memory.h>
#include <gp/base/log/log.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/protocol.h>
#include <gp/version.h>

#include "host_ipc.h"

#include <wil/resource.h>

#include <atomic>
#include <cstdint>
#include <string>

namespace gp::apps::host
{

namespace
{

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

} // namespace

HRESULT SendHostCommand(gp::contracts::ipc::HostCommand command, std::wstring_view sharedStateName,
                        std::wstring_view commandEventName) noexcept
{
    try
    {
        const std::wstring stateName = sharedStateName.empty() ? std::wstring(gp::contracts::ids::kSharedStateName)
                                                               : std::wstring(sharedStateName);
        const std::wstring eventName = commandEventName.empty()
                                           ? std::wstring(gp::contracts::ids::kEngineCommandEvent)
                                           : std::wstring(commandEventName);

        auto sectionRes = SharedStateSection::CreateOrOpen(stateName, gp::contracts::ipc::kSharedStateMagic,
                                                           gp::contracts::ipc::kSharedStateVersion);
        if (sectionRes.Error() == HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH) && CanRebuildSharedState(stateName))
        {
            sectionRes = SharedStateSection::CreateOrOpen(stateName, gp::contracts::ipc::kSharedStateMagic,
                                                          gp::contracts::ipc::kSharedStateVersion);
        }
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

        // 遵循 contracts/ipc/protocol.h 的 SeqLock 奇偶发布语义（兼容 x64 与 ARM64 弱内存序）。
        auto& host = sectionRes.Value().Get()->host;
        std::atomic_ref<uint64_t> sequence(host.commandSeq);
        const uint64_t odd = sequence.load(std::memory_order_relaxed) | 1ULL;
        sequence.store(odd, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acq_rel);

        StoreRelaxed(host.hostPid, static_cast<uint32_t>(::GetCurrentProcessId()));
        StoreRelaxed(host.hostVersion[0], static_cast<uint32_t>(GP_VERSION_MAJOR));
        StoreRelaxed(host.hostVersion[1], static_cast<uint32_t>(GP_VERSION_MINOR));
        StoreRelaxed(host.hostVersion[2], static_cast<uint32_t>(GP_VERSION_PATCH));
        StoreRelaxed(host.hostVersion[3], static_cast<uint32_t>(GP_VERSION_BUILD));
        StoreRelaxed(host.command, command);

        sequence.store(odd + 1ULL, std::memory_order_release);

        const HRESULT setHr = eventRes.Value().Set();
        if (FAILED(setHr))
        {
            GP_LOG_WARN("host", "failed to signal command event '{}': 0x{:08X}", eventName, static_cast<DWORD>(setHr));
            return setHr;
        }

        GP_LOG_INFO("host", "dispatched engine command {} (seq={})", static_cast<uint32_t>(command), odd + 1ULL);
        return S_OK;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

} // namespace gp::apps::host
