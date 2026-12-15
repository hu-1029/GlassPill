#pragma once

#include <gp/engine/hook/hook_spec.h>

#include <cstdint>
#include <list>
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
    void** slot = nullptr;
    void* detour = nullptr;
    void* original = nullptr;
    void* target = nullptr;
    void* replacement = nullptr;
    void* trampoline = nullptr;
    void* detachTarget = nullptr;
    bool pointerHook = false;
    void** output = nullptr;
    void* savedOutput = nullptr;
    bool exchanged = false;
};

struct Group
{
    const HookRegistry* owner = nullptr;
    std::string name;
    std::vector<Entry> entries;
    uint64_t id = 0;
    bool detached = false;
};

enum class Operation
{
    Install,
    Uninstall
};

/// 调用方在检查冲突、执行事务和更新登记表期间持有同一把锁。
HRESULT ApplyTransaction(Group& group, Operation operation, const std::list<Group>& installed) noexcept;
void RestoreOriginalSlots(const Group& group) noexcept;
void ReleaseTrampolines(const Group& group) noexcept;
} // namespace detail
} // namespace gp::engine::hook
