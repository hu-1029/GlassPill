#include "pointer_hook.h"

#include <gp/base/core/error.h>
#include <gp/base/os/module.h>
#include <gp/base/pe/pe_image.h>
#include <gp/engine/hook/iat_hook.h>
#include <gp/engine/hook/vtable_hook.h>
#include <gp/engine/safety/guarded_call.h>

#include <array>
#include <cstring>
#include <limits>

namespace gp::engine::hook
{
namespace detail
{
namespace
{
constexpr DWORD kWritable = PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
constexpr DWORD kReadable = kWritable | PAGE_READONLY | PAGE_EXECUTE_READ;

bool HasProtection(const void* address, DWORD allowed) noexcept
{
    MEMORY_BASIC_INFORMATION page{};
    return address && ::VirtualQuery(address, &page, sizeof(page)) == sizeof(page) && page.State == MEM_COMMIT &&
           !(page.Protect & PAGE_GUARD) && (page.Protect & allowed) != 0;
}

bool ReadableSlot(const void* slot) noexcept
{
    return reinterpret_cast<uintptr_t>(slot) % alignof(void*) == 0 && HasProtection(slot, kReadable);
}

HRESULT ResolveSlot(void* instance, size_t index, bool allowTable, void**& slot) noexcept
{
    if (!ReadableSlot(instance) || IsExecutable(instance))
    {
        return E_POINTER;
    }
    void* table = *static_cast<void**>(instance);
    if (allowTable && IsExecutable(table))
    {
        // 原始表的第一项是 QueryInterface，实例的第一项则是指向数据页的指针。
        table = instance;
    }
    if (!ReadableSlot(table) || IsExecutable(table) || !IsExecutable(*static_cast<void**>(table)))
    {
        return E_POINTER;
    }
    const auto base = reinterpret_cast<uintptr_t>(table);
    if (index > (std::numeric_limits<uintptr_t>::max() - base) / sizeof(void*))
    {
        return E_INVALIDARG;
    }
    slot = reinterpret_cast<void**>(base + index * sizeof(void*));
    MEMORY_BASIC_INFORMATION start{}, end{};
    if (!ReadableSlot(slot) || IsExecutable(slot) || !::VirtualQuery(table, &start, sizeof(start)) ||
        !::VirtualQuery(slot, &end, sizeof(end)) || start.AllocationBase != end.AllocationBase || !IsExecutable(*slot))
    {
        return E_POINTER;
    }
    return S_OK;
}

HRESULT PreparePointer(Entry& entry, const VtableHookSpec& spec)
{
    entry.name = spec.name;
    if (!spec.outOriginal)
    {
        return E_POINTER;
    }
    entry.pointerHook = true;
    entry.detour = spec.replacement;
    entry.output = spec.outOriginal;
    return safety::GuardedCall(
        "hook.vtable", [&] { return ResolveSlot(spec.comInstanceOrVtable, spec.methodIndex, true, entry.slot); });
}

HRESULT PreparePointer(Entry& entry, const IatHookSpec& spec)
{
    entry.name = spec.name;
    if (!spec.module || spec.importDll.empty() || spec.funcName.empty())
    {
        return E_INVALIDARG;
    }
    entry.pointerHook = true;
    entry.detour = spec.replacement;
    entry.output = spec.outOriginal;
    const auto image = base::pe::PeImage::FromModule(spec.module);
    if (!image)
    {
        return image.Error();
    }
    const HRESULT hr = image.Value().ForEachImport(
        [&](std::string_view dll, const base::pe::ImportedSymbol& symbol, uintptr_t address) noexcept {
            if (!symbol.isByOrdinal && symbol.name == spec.funcName && dll.size() == spec.importDll.size() &&
                ::_strnicmp(dll.data(), spec.importDll.data(), dll.size()) == 0)
            {
                entry.slot = reinterpret_cast<void**>(address);
                return false;
            }
            return true;
        });
    if (FAILED(hr))
    {
        return hr;
    }
    return entry.slot ? S_OK : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
}
} // namespace

bool IsExecutable(const void* address) noexcept
{
    return HasProtection(address, PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY);
}

bool IsWritableSlot(void** slot) noexcept
{
    return reinterpret_cast<uintptr_t>(slot) % alignof(void*) == 0 && HasProtection(slot, kWritable);
}

HRESULT PrepareEntry(Entry& entry, const HookSpec& spec)
{
    entry.name = spec.name;
    entry.slot = spec.target;
    entry.detour = spec.detour;
    return S_OK;
}

HRESULT PrepareEntry(Entry& entry, const HookDefinition& spec)
{
    if (const auto* hook = std::get_if<HookSpec>(&spec))
    {
        return PrepareEntry(entry, *hook);
    }
    if (const auto* iat = std::get_if<IatHookSpec>(&spec))
    {
        return PreparePointer(entry, *iat);
    }
    return PreparePointer(entry, std::get<VtableHookSpec>(spec));
}

HRESULT StagePointer(Entry& entry, Operation operation) noexcept
{
    if (!ReadableSlot(entry.slot) || IsExecutable(entry.slot))
    {
        return E_POINTER;
    }
    if (operation == Operation::Uninstall)
    {
        return *entry.slot == entry.detour ? S_OK : HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    if (entry.output && (!IsWritableSlot(entry.output) || entry.output == entry.slot))
    {
        return E_POINTER;
    }
    MEMORY_BASIC_INFORMATION page{};
    if (!IsExecutable(entry.detour) || !IsExecutable(*entry.slot) ||
        !::VirtualQuery(entry.detour, &page, sizeof(page)) || page.Type != MEM_IMAGE ||
        page.AllocationBase != base::os::GetCurrentModule())
    {
        return HRESULT_FROM_WIN32(ERROR_INVALID_ADDRESS);
    }
    entry.original = *entry.slot;
    entry.target = entry.original;
    entry.replacement = entry.detour;
    return S_OK;
}

HRESULT ExchangePointer(Entry& entry, Operation operation) noexcept
{
    const bool install = operation == Operation::Install;
    const auto expected = install ? entry.original : entry.detour;
    const auto desired = install ? entry.detour : entry.original;
    DWORD protection = 0;
    if (!::VirtualProtect(entry.slot, sizeof(void*), PAGE_READWRITE, &protection))
    {
        return base::core::HResultFromLastError();
    }
    // 回调第一次看见替换地址时必须已能读取原方法。外部改写过的槽位不可覆盖。
    if (install && entry.output)
    {
        entry.savedOutput = ::InterlockedExchangePointer(entry.output, entry.original);
    }
    void* old = ::InterlockedExchangePointer(entry.slot, desired);
    entry.exchanged = old == expected;
    if (!entry.exchanged)
    {
        ::InterlockedCompareExchangePointer(entry.slot, old, desired);
        if (install && entry.output)
        {
            ::InterlockedExchangePointer(entry.output, entry.savedOutput);
        }
    }
    DWORD ignored = 0;
    if (!::VirtualProtect(entry.slot, sizeof(void*), protection, &ignored))
    {
        const HRESULT hr = base::core::HResultFromLastError();
        if (entry.exchanged)
        {
            ::InterlockedCompareExchangePointer(entry.slot, expected, desired);
            if (install && entry.output)
            {
                ::InterlockedExchangePointer(entry.output, entry.savedOutput);
            }
            entry.exchanged = false;
        }
        ::VirtualProtect(entry.slot, sizeof(void*), protection, &ignored);
        return hr;
    }
    return entry.exchanged ? S_OK : HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
}

void RollbackPointer(Entry& entry, Operation operation) noexcept
{
    if (!entry.exchanged)
    {
        return;
    }
    entry.exchanged = false;
    DWORD protection = 0;
    if (::VirtualProtect(entry.slot, sizeof(void*), PAGE_READWRITE, &protection))
    {
        const bool install = operation == Operation::Install;
        ::InterlockedCompareExchangePointer(entry.slot, install ? entry.original : entry.detour,
                                            install ? entry.detour : entry.original);
        if (install && entry.output)
        {
            ::InterlockedExchangePointer(entry.output, entry.savedOutput);
        }
        DWORD ignored = 0;
        ::VirtualProtect(entry.slot, sizeof(void*), protection, &ignored);
    }
}
} // namespace detail

gp::Result<void*> ResolveVtableMethod(void* comInstance, size_t methodIndex) noexcept
{
    void* method = nullptr;
    const HRESULT hr = safety::GuardedCall("hook.resolve", [&]() -> HRESULT {
        void** slot = nullptr;
        const HRESULT result = detail::ResolveSlot(comInstance, methodIndex, false, slot);
        if (SUCCEEDED(result))
        {
            method = *slot;
        }
        return result;
    });
    if (FAILED(hr))
    {
        return gp::Fail(hr);
    }
    return gp::Ok(method);
}

HRESULT IatHook::Install(HMODULE module, std::string_view importDll, std::string_view funcName,
                         void* replacement) noexcept
{
    const std::array<HookDefinition, 1> hooks{
        IatHookSpec{funcName, module, importDll, funcName, replacement, &m_original}};
    return m_registry.InstallGroup("iat", hooks);
}

HRESULT IatHook::Uninstall() noexcept
{
    return m_registry.UninstallGroup("iat");
}

HRESULT VtableHook::Install(void* comInstanceOrVtable, size_t methodIndex, void* replacement,
                            void** outOriginal) noexcept
{
    const std::array<HookDefinition, 1> hooks{
        VtableHookSpec{"method", comInstanceOrVtable, methodIndex, replacement, outOriginal}};
    return m_registry.InstallGroup("vtable", hooks);
}

HRESULT VtableHook::Uninstall() noexcept
{
    return m_registry.UninstallGroup("vtable");
}
} // namespace gp::engine::hook
