#include "runtime_ipc.h"

#include <gp/base/log/log.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/protocol.h>
#include <gp/version.h>

#include <wil/resource.h>

#include <algorithm>
#include <atomic>
#include <format>
#include <utility>

namespace gp::engine::runtime
{
namespace
{
namespace ipc = contracts::ipc;
using Mapping = base::ipc::SharedSection<ipc::SharedStateV1>;

std::wstring ObjectName(std::wstring_view prefix, std::wstring_view name)
{
    std::wstring result(name);
    result.insert(result.find(L'\\') + 1, prefix);
    return result;
}

// 同名旧映射可能还由宿主持有。只能释放自己的视图后尝试重建，绝不覆盖已有的异版布局。
bool CanRebuild(const std::wstring& name) noexcept
{
    wil::unique_handle mapping(::OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str()));
    if (!mapping)
    {
        return ::GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    wil::unique_mapview_ptr<void> view(
        ::MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, sizeof(base::ipc::SharedHeader)));
    const auto* header = static_cast<const base::ipc::SharedHeader*>(view.get());
    return header && header->magic == ipc::kSharedStateMagic &&
           ipc::NegotiateProtocolVersion(ipc::kSharedStateVersion, header->version) ==
               ipc::VersionNegotiationAction::RebuildSharedState;
}

template <class T> void Store(T& destination, T value) noexcept
{
    static_assert(std::atomic_ref<T>::is_always_lock_free);
    std::atomic_ref<T>(destination).store(value, std::memory_order_relaxed);
}

template <class T, size_t N> void StoreArray(T (&destination)[N], const T (&source)[N]) noexcept
{
    for (size_t i = 0; i < N; ++i)
    {
        Store(destination[i], source[i]);
    }
}
} // namespace

HRESULT RuntimeIpc::AcquireInstance(std::wstring_view prefix)
{
    auto mutex = base::ipc::NamedMutex::Create(
        ObjectName(prefix, std::format(contracts::ids::kEngineInstanceMutexFormat, ::GetCurrentProcessId())));
    if (!mutex)
    {
        return mutex.Error();
    }
    if (mutex.Value().AlreadyExisted())
    {
        return S_FALSE;
    }
    m_instance = std::move(mutex).Value();
    return S_OK;
}

HRESULT RuntimeIpc::Open(std::wstring_view prefix, uint32_t loadPath)
{
    state.enginePid = ::GetCurrentProcessId();
    state.engineVersion[0] = GP_VERSION_MAJOR;
    state.engineVersion[1] = GP_VERSION_MINOR;
    state.engineVersion[2] = GP_VERSION_PATCH;
    state.engineVersion[3] = GP_VERSION_BUILD;
    state.loadPath = loadPath;

    const auto name = ObjectName(prefix, contracts::ids::kSharedStateName);
    auto mapping = Mapping::CreateOrOpen(name, ipc::kSharedStateMagic, ipc::kSharedStateVersion);
    if (mapping.Error() == HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH) && CanRebuild(name))
    {
        mapping = Mapping::CreateOrOpen(name, ipc::kSharedStateMagic, ipc::kSharedStateVersion);
    }
    if (!mapping)
    {
        return mapping.Error();
    }
    auto status = base::ipc::NamedEvent::Create(ObjectName(prefix, contracts::ids::kEngineStatusEvent));
    auto command = base::ipc::NamedEvent::Create(ObjectName(prefix, contracts::ids::kEngineCommandEvent));
    if (!status || !command)
    {
        return !status ? status.Error() : command.Error();
    }
    m_section = std::move(mapping).Value();
    m_status = std::move(status).Value();
    m_command = std::move(command).Value();
    // 同一映射中重启不得重复执行已经确认的宿主命令。
    state.commandAckSeq = std::atomic_ref<uint64_t>(m_section.Get()->engine.commandAckSeq).load();
    return S_OK;
}

void RuntimeIpc::UpdateFeatures(std::span<const FeatureSnapshot> features) noexcept
{
    const size_t count = std::min(features.size(), ipc::kMaxFeatureSlots);
    state.featureCount = static_cast<uint32_t>(count);
    for (size_t i = 0; i < count; ++i)
    {
        auto& slot = state.features[i];
        slot = {};
        std::copy_n(features[i].id.data(), std::min(features[i].id.size(), sizeof(slot.id) - 1), slot.id);
        slot.status = features[i].status;
        slot.lastError = features[i].lastError;
    }
}

void RuntimeIpc::Publish() noexcept
{
    if (!m_section.IsValid())
    {
        return;
    }
    auto& out = m_section.Get()->engine;
    std::atomic_ref<uint64_t> sequence(out.statusSeq);
    // 上一写者可能在奇数态退出。发布前保持奇数，最后一次 release 存储才对读者可见。
    const uint64_t odd = sequence.load(std::memory_order_relaxed) | 1ULL;
    sequence.store(odd, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_acq_rel);
    Store(out.enginePid, state.enginePid);
    StoreArray(out.engineVersion, state.engineVersion);
    Store(out.status, state.status);
    Store(out.safeModeReason, state.safeModeReason);
    Store(out.loadPath, state.loadPath);
    Store(out.commandAckSeq, state.commandAckSeq);
    Store(out.lastError, state.lastError);
    StoreArray(out.lastErrorSource, state.lastErrorSource);
    Store(out.featureCount, state.featureCount);
    for (size_t i = 0; i < ipc::kMaxFeatureSlots; ++i)
    {
        StoreArray(out.features[i].id, state.features[i].id);
        Store(out.features[i].status, state.features[i].status);
        Store(out.features[i].lastError, state.features[i].lastError);
    }
    sequence.store(odd + 1, std::memory_order_release);
    if (FAILED(m_status.Set()))
    {
        GP_LOG_WARN("runtime", "status notification failed");
    }
}

bool RuntimeIpc::ReadCommand(ipc::HostCommand& command, uint64_t& sequence) noexcept
{
    auto& host = m_section.Get()->host;
    const std::atomic_ref<uint64_t> seq(host.commandSeq);
    for (uint32_t attempt = 0; attempt < ipc::kSeqLockMaxReadRetries; ++attempt)
    {
        const uint64_t before = seq.load(std::memory_order_acquire);
        if (!ipc::IsSeqWriteInProgress(before))
        {
            const auto value = std::atomic_ref<ipc::HostCommand>(host.command).load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (ipc::IsSeqSnapshotConsistent(before, seq.load(std::memory_order_relaxed)))
            {
                sequence = before;
                command = value;
                return true;
            }
        }
        YieldProcessor();
    }
    return false;
}

HANDLE RuntimeIpc::CommandEvent() const noexcept
{
    return m_command.Get();
}

void RuntimeIpc::Close() noexcept
{
    m_command.Close();
    m_status.Close();
    m_section.Close();
}

void RuntimeIpc::ReleaseInstance() noexcept
{
    m_instance.Close();
}
} // namespace gp::engine::runtime
