#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/engine/hook/hook_registry.h>

#include "transaction.h"

#include <wil/result.h>

#include <algorithm>
#include <cstddef>
#include <mutex>
#include <utility>

namespace gp::engine::hook
{
namespace
{
using detail::Group;
using detail::Operation;

// 所有服务实例共享事务和目标地址的所有权检查，组名与诊断视图则按实例隔离。
std::mutex g_mutex;
std::vector<Group> g_groups;

auto FindGroup(const HookRegistry* owner, std::string_view name) noexcept
{
    return std::find_if(g_groups.begin(), g_groups.end(),
                        [&](const Group& group) { return group.owner == owner && group.name == name; });
}

HRESULT RemoveGroup(std::vector<Group>::iterator it) noexcept
{
    const HRESULT hr = detail::ApplyTransaction(*it, Operation::Uninstall, {});
    if (SUCCEEDED(hr))
    {
        GP_LOG_INFO("hook", "uninstall group '{}' ok", it->name);
        g_groups.erase(it);
    }
    return hr;
}
} // namespace

HookRegistry::~HookRegistry() noexcept
{
    UninstallAll();
    const std::lock_guard lock(g_mutex);
    for (auto& group : g_groups)
    {
        if (group.owner == this)
        {
            // 撤销失败的地址仍须防重，不能让复用本对象地址的新服务接管失效指针槽。
            group.owner = nullptr;
        }
    }
}

HRESULT HookRegistry::InstallGroup(std::string_view group, std::span<const HookSpec> hooks) noexcept
try
{
    if (group.empty() || hooks.empty())
    {
        return E_INVALIDARG;
    }
    const std::lock_guard lock(g_mutex);
    if (FindGroup(this, group) != g_groups.end())
    {
        GP_LOG_ERROR("hook", "install group '{}' failed: already installed", group);
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }

    // 提交前完成所有登记所需的分配，成功后只移动已构造好的记录。
    Group pending{this, std::string(group), {}};
    pending.entries.reserve(hooks.size());
    for (const auto& hook : hooks)
    {
        pending.entries.push_back({std::string(hook.name), hook.target, hook.detour});
    }
    g_groups.reserve(g_groups.size() + 1);
    const HRESULT hr = detail::ApplyTransaction(pending, Operation::Install, g_groups);
    if (SUCCEEDED(hr))
    {
        g_groups.push_back(std::move(pending));
        GP_LOG_INFO("hook", "install group '{}' ok ({} hooks)", group, hooks.size());
    }
    return hr;
}
CATCH_RETURN()

HRESULT HookRegistry::UninstallGroup(std::string_view group) noexcept
{
    const std::lock_guard lock(g_mutex);
    const auto it = FindGroup(this, group);
    return it == g_groups.end() ? S_FALSE : RemoveGroup(it);
}

void HookRegistry::UninstallAll() noexcept
{
    const std::lock_guard lock(g_mutex);
    for (auto i = g_groups.size(); i > 0; --i)
    {
        if (g_groups[i - 1].owner == this)
        {
            RemoveGroup(g_groups.begin() + static_cast<std::ptrdiff_t>(i - 1));
        }
    }
}

bool HookRegistry::IsInstalled(std::string_view group) const noexcept
{
    const std::lock_guard lock(g_mutex);
    return FindGroup(this, group) != g_groups.end();
}

std::vector<HookInfo> HookRegistry::Snapshot() const
{
    std::vector<HookInfo> result;
    {
        const std::lock_guard lock(g_mutex);
        for (const auto& group : g_groups)
        {
            if (group.owner == this)
            {
                for (const auto& entry : group.entries)
                {
                    result.push_back({group.name, entry.name, entry.target, {}, 0});
                }
            }
        }
    }
    // 查询路径可能获取加载器锁，避免与事务锁嵌套。
    for (auto& info : result)
    {
        HMODULE module = nullptr;
        if (::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                 static_cast<LPCWSTR>(info.target), &module))
        {
            info.offset = reinterpret_cast<uintptr_t>(info.target) - reinterpret_cast<uintptr_t>(module);
            info.module = base::os::GetModulePath(module).ValueOr(L"");
        }
    }
    return result;
}
} // namespace gp::engine::hook
