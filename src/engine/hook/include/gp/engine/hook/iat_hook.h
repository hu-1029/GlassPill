#pragma once

#include <gp/engine/hook/hook_registry.h>

namespace gp::engine::hook
{
/// 仅修改指定已加载模块的命名导入。模块须保持加载直至成功撤销。
/// 独立安装的回调使用 GP_HOOK_GUARD("iat")。按功能隔离排空时使用 IatHookSpec。
class IatHook final : private base::core::NonMovable
{
  public:
    HRESULT Install(HMODULE module, std::string_view importDll, std::string_view funcName, void* replacement) noexcept;
    HRESULT Uninstall() noexcept;
    [[nodiscard]] void* Original() const noexcept
    {
        return m_original;
    }

  private:
    void* m_original = nullptr;
    HookRegistry m_registry;
};
} // namespace gp::engine::hook
