#pragma once

#include <gp/base/core/win32.h>

#include <span>
#include <string>
#include <vector>

namespace gp::engine::hook
{
class HookRegistry;

namespace detail
{
struct Entry
{
    std::string name;
    void** slot;
    void* detour;
    void* original = nullptr;
    void* target = nullptr;
    void* replacement = nullptr;
    void* trampoline = nullptr;
};

struct Group
{
    const HookRegistry* owner;
    std::string name;
    std::vector<Entry> entries;
};

enum class Operation
{
    Install,
    Uninstall
};

/// 调用方在检查冲突、执行事务和更新登记表期间持有同一把锁。
HRESULT ApplyTransaction(Group& group, Operation operation, std::span<const Group> installed) noexcept;
} // namespace detail
} // namespace gp::engine::hook
