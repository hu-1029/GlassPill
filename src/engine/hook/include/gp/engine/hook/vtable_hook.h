#pragma once

#include <gp/base/core/result.h>
#include <gp/engine/hook/hook_registry.h>

namespace gp::engine::hook
{
/// 只接受接口实例。调用方按接口契约提供方法索引，虚表本身不记录长度。
[[nodiscard]] gp::Result<void*> ResolveVtableMethod(void* comInstance, size_t methodIndex) noexcept;

/// 按共享虚表的槽位去重，影响使用该槽位的所有实例。
/// 独立安装的回调使用 GP_HOOK_GUARD("vtable")。按功能隔离排空时使用 VtableHookSpec。
class VtableHook final : private base::core::NonMovable
{
  public:
    HRESULT Install(void* comInstanceOrVtable, size_t methodIndex, void* replacement, void** outOriginal) noexcept;
    HRESULT Uninstall() noexcept;

  private:
    HookRegistry m_registry;
};
} // namespace gp::engine::hook
