#include "transaction.h"

#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/log/log.h>
#include <gp/engine/safety/guarded_call.h>

#include "pointer_hook.h"

#include <detours/detours.h>
#include <wil/resource.h>
#include <wil/result.h>

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <tlhelp32.h>
#include <utility>

// 由静态库按本次事务的实际指令边界检查冲突，并在恢复线程前原子发布跳板地址。
extern "C" BOOL WINAPI GpDetourNeedsRedirect(ULONG_PTR ip);
extern "C" LONG WINAPI GpDetourCommit(void*** failed, BOOL defer);
extern "C" void WINAPI GpDetourRelease(void* code);

namespace gp::engine::hook::detail
{
namespace
{
bool Conflicts(const Entry& entry, std::span<const Entry> others) noexcept
{
    return std::any_of(others.begin(), others.end(), [&](const Entry& other) {
        // 不同模块可各自替换同一导入函数，两个虚表也可共享原方法。
        if (entry.slot == other.slot || entry.slot == other.output ||
            (entry.output && (entry.output == other.slot || entry.output == other.output)))
        {
            return true;
        }
        if (entry.pointerHook && other.pointerHook)
        {
            return false;
        }
        return entry.target == other.target || entry.target == other.replacement || entry.replacement == other.target ||
               entry.target == other.trampoline || entry.replacement == other.trampoline;
    });
}

HRESULT Stage(Entry& entry, Operation operation, std::span<const Entry> previous, const std::list<Group>& installed)
{
    if (entry.name.empty())
    {
        return E_INVALIDARG;
    }
    if (entry.pointerHook)
    {
        const HRESULT hr = StagePointer(entry, operation);
        if (FAILED(hr) || operation == Operation::Uninstall)
        {
            return hr;
        }
    }
    else
    {
        if (!IsWritableSlot(entry.slot))
        {
            return E_POINTER;
        }
        if (operation == Operation::Uninstall)
        {
            if (*entry.slot != entry.trampoline || !IsExecutable(entry.trampoline) || !IsExecutable(entry.target))
            {
                return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
            }
            // 拆除时先由内部副本承接库写回的入口，保持调用方原指针槽指向跳板直至活动回调排空。
            entry.detachTarget = entry.trampoline;
            const LONG error = ::DetourDetach(&entry.detachTarget, entry.detour);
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
    }
    if (entry.target == entry.replacement || Conflicts(entry, previous) ||
        std::any_of(installed.begin(), installed.end(),
                    [&](const Group& group) { return Conflicts(entry, group.entries); }))
    {
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }
    if (entry.pointerHook)
    {
        return S_OK;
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

HRESULT Run(Group& group, Operation operation, const std::list<Group>& installed, std::string_view& failedHook)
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
#if defined(_M_X64)
    const bool hasInline = std::any_of(entries.begin(), entries.end(), [](const Entry& e) { return !e.pointerHook; });
#endif
    for (const auto& thread : threads)
    {
        const LONG error = ::DetourUpdateThread(thread.get());
        if (error != NO_ERROR)
        {
            return HRESULT_FROM_WIN32(error);
        }
#if defined(_M_X64)
        // DLL 的 CET 标记不能改变宿主的上下文校验策略。若提交将改写 RIP，在任何槽位交换前中止。
        if (hasInline)
        {
            CONTEXT context{};
            context.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
            if (!::GetThreadContext(thread.get(), &context))
            {
                return base::core::HResultFromLastError();
            }
            if (::GpDetourNeedsRedirect(context.Rip))
            {
                return HRESULT_FROM_WIN32(ERROR_RETRY);
            }
        }
#endif
    }
    // 所有校验和可能分配的操作已完成。槽位交换与内联修改共用同一挂起窗口。
    auto undo = base::core::MakeScopeExit([&]() noexcept {
        for (size_t i = 0; i < entries.size(); ++i)
        {
            RollbackPointer(entries[operation == Operation::Install ? entries.size() - 1 - i : i], operation);
        }
    });
    for (size_t i = 0; i < entries.size(); ++i)
    {
        auto& entry = entries[operation == Operation::Install ? i : entries.size() - 1 - i];
        if (entry.pointerHook)
        {
            const HRESULT hr = ExchangePointer(entry, operation);
            if (FAILED(hr))
            {
                failedHook = entry.name;
                return hr;
            }
        }
    }
    void** failedSlot = nullptr;
    const LONG error = ::GpDetourCommit(&failedSlot, operation == Operation::Uninstall ? TRUE : FALSE);
    abort.Dismiss(); // CommitEx 与 Commit 一样，失败时已在库内终止事务。
    if (error != NO_ERROR)
    {
        for (const auto& entry : entries)
        {
            if (entry.slot == failedSlot || &entry.detachTarget == failedSlot)
            {
                failedHook = entry.name;
                break;
            }
        }
        return HRESULT_FROM_WIN32(error);
    }
    undo.Dismiss();
    for (auto& entry : entries)
    {
        if (entry.pointerHook)
        {
            entry.exchanged = false;
            continue;
        }
        if (operation == Operation::Install)
        {
            entry.trampoline = *entry.slot;
        }
    }
    return S_OK;
}
} // namespace

void RestoreOriginalSlots(const Group& group) noexcept
{
    for (const auto& entry : group.entries)
    {
        if (!entry.pointerHook && entry.trampoline && IsWritableSlot(entry.slot))
        {
            ::InterlockedCompareExchangePointer(entry.slot, entry.original, entry.trampoline);
        }
    }
}

void ReleaseTrampolines(const Group& group) noexcept
{
    if (std::none_of(group.entries.begin(), group.entries.end(),
                     [](const Entry& e) { return e.trampoline != nullptr; }))
    {
        return;
    }
    // 只有在库成功将跳板池切换为可写状态后才能归还。失败时宁可保留。
    const LONG begin = ::DetourTransactionBegin();
    if (begin != NO_ERROR)
    {
        if (begin != ERROR_INVALID_OPERATION)
        {
            ::DetourTransactionAbort();
        }
        GP_LOG_WARN("hook", "retain trampolines for '{}': begin failed ({})", group.name, begin);
        return;
    }
    for (const auto& entry : group.entries)
    {
        if (entry.trampoline)
        {
            ::GpDetourRelease(entry.trampoline);
        }
    }
    ::DetourTransactionCommit();
}

HRESULT ApplyTransaction(Group& group, Operation operation, const std::list<Group>& installed) noexcept
try
{
    std::string_view failedHook = "<transaction>";
    HRESULT hr = Run(group, operation, installed, failedHook);
    // Run 的事务守卫已经恢复全部线程，让占用补丁区或跳板的线程先离开。持续冲突则交由调用方降级。
    constexpr int kMaxRetries = 8;
    for (int retry = 0; hr == HRESULT_FROM_WIN32(ERROR_RETRY) && retry < kMaxRetries; ++retry)
    {
        ::SwitchToThread();
        hr = Run(group, operation, installed, failedHook);
    }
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
