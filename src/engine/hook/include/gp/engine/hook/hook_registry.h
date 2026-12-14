#pragma once

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>
#include <gp/engine/hook/hook_spec.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gp::engine::hook
{
struct HookInfo
{
    std::string group;
    std::string name;
    void* target;        // 实际挂钩入口，始终指向原代码位置。
    std::wstring module; // 模块完整路径，非映像内存或查询失败时为空。
    uintptr_t offset;    // 相对于模块基址的偏移。
};

/// 由装配方注册到 ServiceRegistry。管理操作串行化，禁止在钩子回调或 DllMain 中调用。
class HookRegistry final : private base::core::NonMovable
{
  public:
    HookRegistry() = default;
    ~HookRegistry() noexcept;

    /// 整组提交。空组或空名称无效，组名或挂钩目标重复返回 ERROR_ALREADY_EXISTS 对应的 HRESULT。
    HRESULT InstallGroup(std::string_view group, std::span<const HookSpec> hooks) noexcept;
    HRESULT InstallGroup(std::string_view group, std::span<const HookDefinition> hooks) noexcept;
    /// 所有回调首行须使用 GP_HOOK_GUARD(组名)，原函数指针只能在守卫作用域内使用。
    /// 未安装返回 S_FALSE。拆除失败保留记录供重试。排空超时返回 ERROR_TIMEOUT 对应的 HRESULT，
    /// 此时入口已经恢复，引擎保留跳板，调用方也必须保留回调仍在使用的资源。
    HRESULT UninstallGroup(std::string_view group) noexcept;
    /// 按安装逆序逐组撤销，单组失败仍继续处理其他组。
    void UninstallAll() noexcept;
    [[nodiscard]] bool IsInstalled(std::string_view group) const noexcept;
    [[nodiscard]] std::vector<HookInfo> Snapshot() const;

  private:
    template <class Spec> HRESULT Install(std::string_view group, std::span<const Spec> hooks) noexcept;
};
} // namespace gp::engine::hook
