#include "transaction.h"

#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/log/log.h>
#include <gp/engine/safety/guarded_call.h>

#include <detours/detours.h>
#include <wil/resource.h>
#include <wil/result.h>

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <tlhelp32.h>
#include <utility>

namespace gp::engine::hook::detail
{
namespace
{
bool HasProtection(const void* address, DWORD allowed) noexcept
{
    MEMORY_BASIC_INFORMATION page{};
    return address && ::VirtualQuery(address, &page, sizeof(page)) == sizeof(page) && page.State == MEM_COMMIT &&
           !(page.Protect & PAGE_GUARD) && (page.Protect & allowed) != 0;
}

bool IsExecutable(const void* address) noexcept
{
    return HasProtection(address, PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
}

bool Conflicts(const Entry& entry, std::span<const Entry> others) noexcept
{
    return std::any_of(others.begin(), others.end(), [&](const Entry& other) {
        return entry.slot == other.slot || entry.target == other.target || entry.target == other.replacement ||
               entry.replacement == other.target || entry.target == other.trampoline ||
               entry.replacement == other.trampoline;
    });
}

HRESULT Stage(Entry& entry, Operation operation, std::span<const Entry> previous, std::span<const Group> installed)
{
    if (entry.name.empty())
    {
        return E_INVALIDARG;
    }
    // 提交会写回整个指针，先排除只读、未对齐及跨页的槽。
    constexpr DWORD kWritable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if (reinterpret_cast<uintptr_t>(entry.slot) % alignof(void*) != 0 || !HasProtection(entry.slot, kWritable))
    {
        return E_POINTER;
    }
    if (operation == Operation::Uninstall)
    {
        if (*entry.slot != entry.trampoline || !IsExecutable(entry.trampoline) || !IsExecutable(entry.target))
        {
            return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
        }
        const LONG error = ::DetourDetach(entry.slot, entry.detour);
        return HRESULT_FROM_WIN32(error);
    }

    entry.original = *entry.slot;
    if (!IsExecutable(entry.original) || !IsExecutable(entry.detour))
    {
        return HRESULT_FROM_WIN32(ERROR_INVALID_ADDRESS);
    }
    // 导入跳转桩与真实入口可能是同一目标，按库实际解析的地址校验和防重。
    entry.target = ::DetourCodeFromPointer(entry.original, nullptr);
    entry.replacement = ::DetourCodeFromPointer(entry.detour, nullptr);
    if (!IsExecutable(entry.target) || !IsExecutable(entry.replacement))
    {
        return HRESULT_FROM_WIN32(ERROR_INVALID_ADDRESS);
    }
    if (entry.target == entry.replacement || Conflicts(entry, previous) ||
        std::any_of(installed.begin(), installed.end(),
                    [&](const Group& group) { return Conflicts(entry, group.entries); }))
    {
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }
    const LONG error = ::DetourAttach(entry.slot, entry.detour);
    return HRESULT_FROM_WIN32(error);
}

HRESULT CollectThreads(std::vector<wil::unique_handle>& threads)
{
    const HANDLE raw = ::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (raw == INVALID_HANDLE_VALUE)
    {
        return base::core::HResultFromLastError();
    }
    const wil::unique_handle snapshot(raw);
    const DWORD pid = ::GetCurrentProcessId();
    const DWORD current = ::GetCurrentThreadId();
    THREADENTRY32 item{};
    item.dwSize = sizeof(item);
    if (!::Thread32First(snapshot.get(), &item))
    {
        return base::core::HResultFromLastError();
    }
    do
    {
        if (item.th32OwnerProcessID == pid && item.th32ThreadID != current)
        {
            constexpr DWORD kAccess = THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT;
            wil::unique_handle thread(::OpenThread(kAccess, FALSE, item.th32ThreadID));
            if (thread)
            {
                threads.push_back(std::move(thread));
            }
            else
            {
                const DWORD error = ::GetLastError();
                GP_LOG_WARN("hook", "OpenThread({}) failed: error={}, skipping", item.th32ThreadID, error);
            }
        }
        item.dwSize = sizeof(item);
    } while (::Thread32Next(snapshot.get(), &item));
    const DWORD error = ::GetLastError();
    return error == ERROR_NO_MORE_FILES ? S_OK : HRESULT_FROM_WIN32(error);
}

HRESULT Run(Group& group, Operation operation, std::span<const Group> installed, std::string_view& failedHook)
{
    // 句柄必须晚于事务守卫析构，回滚也需要用它们恢复线程。
    std::vector<wil::unique_handle> threads;
    const LONG begin = ::DetourTransactionBegin();
    if (begin == ERROR_INVALID_OPERATION)
    {
        return HRESULT_FROM_WIN32(begin);
    }
    // 库取得事务所有权后，准备跳板页仍可能失败。
    auto abort = base::core::MakeScopeExit([]() noexcept { ::DetourTransactionAbort(); });
    if (begin != NO_ERROR)
    {
        return HRESULT_FROM_WIN32(begin);
    }

    const std::span<Entry> entries(group.entries);
    for (size_t i = 0; i < entries.size(); ++i)
    {
        auto& entry = entries[operation == Operation::Install ? i : entries.size() - 1 - i];
        failedHook = entry.name;
        // 解析跳转和复制指令可能访问入口页以外的内存，事务守卫须在异常隔离层外。
        const HRESULT hr =
            safety::GuardedCall("hook.stage", [&] { return Stage(entry, operation, entries.first(i), installed); });
        if (FAILED(hr))
        {
            return hr;
        }
    }
    failedHook = "<transaction>";
    RETURN_IF_FAILED(CollectThreads(threads));

    // 挂起窗口内不做日志、容器扩容或模块查询。任何更新失败都必须中止整组。
    for (const auto& thread : threads)
    {
        const LONG error = ::DetourUpdateThread(thread.get());
        if (error != NO_ERROR)
        {
            return HRESULT_FROM_WIN32(error);
        }
    }
    void** failedSlot = nullptr;
    const LONG error = ::DetourTransactionCommitEx(&failedSlot);
    abort.Dismiss(); // CommitEx 与 Commit 一样，失败时已在库内终止事务。
    if (error != NO_ERROR)
    {
        for (const auto& entry : entries)
        {
            if (entry.slot == failedSlot)
            {
                failedHook = entry.name;
                break;
            }
        }
        return HRESULT_FROM_WIN32(error);
    }
    for (auto& entry : entries)
    {
        if (operation == Operation::Install)
        {
            entry.trampoline = *entry.slot;
        }
        else if (entry.original != entry.target)
        {
            // 库恢复的是实际入口，调用方可能保存的是跳转桩。
            *entry.slot = entry.original;
        }
    }
    return S_OK;
}
} // namespace

HRESULT ApplyTransaction(Group& group, Operation operation, std::span<const Group> installed) noexcept
try
{
    std::string_view failedHook = "<transaction>";
    const HRESULT hr = Run(group, operation, installed, failedHook);
    if (FAILED(hr))
    {
        GP_LOG_ERROR("hook", "{} group '{}' failed: hook='{}' hr=0x{:08X}",
                     operation == Operation::Install ? "install" : "uninstall", group.name, failedHook,
                     static_cast<uint32_t>(hr));
    }
    return hr;
}
CATCH_RETURN()
} // namespace gp::engine::hook::detail
