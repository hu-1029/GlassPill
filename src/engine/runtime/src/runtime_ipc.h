#pragma once

#include <gp/base/ipc/named_objects.h>
#include <gp/base/ipc/shared_memory.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/engine/runtime/feature_manager.h>

#include <span>
#include <string>
#include <string_view>

namespace gp::engine::runtime
{
/// 保持契约规定的内嵌序列号布局，不能把分区重新解释为另有头部的 SeqLock<T>。
class RuntimeIpc
{
  public:
    HRESULT AcquireInstance(std::wstring_view prefix);
    HRESULT Open(std::wstring_view prefix, uint32_t loadPath);
    void Publish() noexcept;
    void UpdateFeatures(std::span<const FeatureSnapshot> features) noexcept;
    [[nodiscard]] bool ReadCommand(contracts::ipc::HostCommand& command, uint64_t& sequence) noexcept;
    [[nodiscard]] HANDLE CommandEvent() const noexcept;
    void Close() noexcept;
    void ReleaseInstance() noexcept;

    // 仅引擎线程修改此本地快照，Publish 时一次性提交。
    contracts::ipc::EngineSection state{};

  private:
    base::ipc::NamedMutex m_instance;
    base::ipc::SharedSection<contracts::ipc::SharedStateV1> m_section;
    base::ipc::NamedEvent m_status;
    base::ipc::NamedEvent m_command;
};
} // namespace gp::engine::runtime
