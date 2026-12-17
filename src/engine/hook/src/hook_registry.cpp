#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/engine/hook/call_guard.h>
#include <gp/engine/hook/hook_registry.h>

#include "pointer_hook.h"
#include "transaction.h"

#include <wil/result.h>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <list>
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
std::list<Group> g_groups;
uint64_t g_sequence = 0;

auto FindGroup(const HookRegistry* owner, std::string_view name) noexcept
{
    return std::find_if(g_groups.begin(), g_groups.end(),
                        [&](const Group& group) { return group.owner == owner && group.name == name; });
}

HRESULT RemoveGroup(std::list<Group>::iterator it, std::unique_lock<std::mutex>& lock) noexcept
{
    Group& group = *it;
    if (group.detached)
    {
        return HRESULT_FROM_WIN32(ERROR_BUSY);
    }
    const HRESULT hr = detail::ApplyTransaction(group, Operation::Uninstall, g_groups);
    if (FAILED(hr))
    {
        return hr;
    }
    group.detached = true;
    // 链表节点在等待期间仍占有目标与原函数槽。其他组可继续登记、查询和撤销。
    using Clock = std::chrono::steady_clock;
    const auto end = Clock::now() + std::chrono::seconds(2);
    const auto drain = [&] {
        auto count = CallGuard::ActiveCount(group.name);
        if (count)
        {
            lock.unlock();
            while (CallGuard::ActiveCount(group.name) && Clock::now() < end)
            {
                ::Sleep(1);
            }
            lock.lock();
            count = CallGuard::ActiveCount(group.name);
        }
        return count;
    };
    auto count = drain();
    if (!count)
    {
        detail::RestoreOriginalSlots(group);
        // 已进入回调但尚未递增守卫的线程，可能在首次归零与原子写回之间取得跳板。
        // 写回后新读者只能取得原入口，回收前用同一超时预算等最后一批读者退出。
        count = drain();
    }
    if (count)
    {
        GP_LOG_WARN("hook", "drain timeout for group '{}': {} active calls, retaining resources", group.name, count);
        // 入口已恢复。保留目标所有权及跳板，避免重装覆盖仍在执行的回调所用的原指针。
        group.owner = nullptr;
        return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }
    detail::ReleaseTrampolines(group);
    GP_LOG_INFO("hook", "uninstall group '{}' ok", group.name);
    g_groups.erase(it);
    return S_OK;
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
{
    return Install(group, hooks);
}

HRESULT HookRegistry::InstallGroup(std::string_view group, std::span<const HookDefinition> hooks) noexcept
{
    return Install(group, hooks);
}

template <class Spec> HRESULT HookRegistry::Install(std::string_view group, std::span<const Spec> hooks) noexcept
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

    // 超时后即使最终排空也不再回收旧跳板，仅恢复原函数槽并移除防重记录，允许以后重新安装。
    g_groups.remove_if([](const Group& item) {
        if (!item.owner && item.detached && CallGuard::ActiveCount(item.name) == 0)
        {
            detail::RestoreOriginalSlots(item);
            return true;
        }
        return false;
    });

    // 提交前完成所有登记所需的分配，成功后只移动已构造好的记录。
    std::list<Group> staged;
    auto& pending = staged.emplace_back();
    pending.owner = this;
    pending.name = group;
    pending.id = ++g_sequence;
    pending.entries.reserve(hooks.size());
    for (const auto& hook : hooks)
    {
        auto& entry = pending.entries.emplace_back();
        const HRESULT prepare = detail::PrepareEntry(entry, hook);
        if (FAILED(prepare))
        {
            GP_LOG_ERROR("hook", "install group '{}' failed: hook='{}' hr=0x{:08X}", group, entry.name,
                         static_cast<uint32_t>(prepare));
            return prepare;
        }
    }
    CallGuard::Prepare(group);
    const HRESULT hr = detail::ApplyTransaction(pending, Operation::Install, g_groups);
    if (SUCCEEDED(hr))
    {
        g_groups.splice(g_groups.end(), staged);
        GP_LOG_INFO("hook", "install group '{}' ok ({} hooks)", group, hooks.size());
    }
    return hr;
}
CATCH_RETURN()

HRESULT HookRegistry::UninstallGroup(std::string_view group) noexcept
{
    std::unique_lock lock(g_mutex);
    const auto it = FindGroup(this, group);
    return it == g_groups.end() ? S_FALSE : RemoveGroup(it, lock);
}

void HookRegistry::UninstallAll() noexcept
{
    std::unique_lock lock(g_mutex);
    auto last = g_sequence;
    // 排空会临时释放锁，不跨等待保存其他节点的迭代器，也不处理等待期间新安装的组。
    while (last)
    {
        auto it = std::find_if(g_groups.rbegin(), g_groups.rend(), [&](const Group& item) {
            return item.owner == this && !item.detached && item.id <= last;
        });
        if (it == g_groups.rend())
        {
            break;
        }
        last = it->id - 1;
        RemoveGroup(std::prev(it.base()), lock);
    }
}

bool HookRegistry::IsInstalled(std::string_view group) const noexcept
{
    const std::lock_guard lock(g_mutex);
    const auto it = FindGroup(this, group);
    return it != g_groups.end() && !it->detached;
}

std::vector<HookInfo> HookRegistry::Snapshot() const
{
    std::vector<HookInfo> result;
    {
        const std::lock_guard lock(g_mutex);
        for (const auto& group : g_groups)
        {
            if (group.owner == this && !group.detached)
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
