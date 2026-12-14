#include <gp/engine/hook/call_guard.h>
#include <gp/engine/hook/iat_hook.h>
#include <gp/engine/hook/vtable_hook.h>

#include <gtest/gtest.h>
#include <wil/resource.h>

#include <array>
#include <cstring>
#include <limits>
#include <unknwn.h>

extern "C" __declspec(dllimport) ULONGLONG WINAPI GpReadClock() noexcept;

namespace
{
using gp::engine::hook::HookDefinition;
using gp::engine::hook::HookRegistry;
using gp::engine::hook::IatHook;
using gp::engine::hook::IatHookSpec;
using gp::engine::hook::MakeHook;
using gp::engine::hook::ResolveVtableMethod;
using gp::engine::hook::VtableHook;
using gp::engine::hook::VtableHookSpec;

constexpr ULONGLONG kTestClock = 0x123456789ABCDEF0ULL;

ULONGLONG WINAPI ReadClockHook() noexcept
{
    GP_HOOK_GUARD("iat");
    return kTestClock;
}

TEST(IatHookTest, OnlySelectedModuleUsesReplacement)
{
    EXPECT_NE(GpReadClock(), kTestClock);
    const auto module = ::GetModuleHandleW(L"gp_iat_target.dll");
    ASSERT_NE(module, nullptr);
    IatHook hook;
    auto* replacement = reinterpret_cast<void*>(ReadClockHook);
    EXPECT_TRUE(FAILED(hook.Install(module, "kernel32.dll", "MissingFunction", replacement)));
    ASSERT_EQ(hook.Install(module, "kernel32.dll", "GetTickCount64", replacement), S_OK);
    EXPECT_EQ(GpReadClock(), kTestClock);
    EXPECT_NE(::GetTickCount64(), kTestClock);
    EXPECT_NE(hook.Original(), nullptr);
    EXPECT_NE(hook.Original(), replacement);
    IatHook another;
    EXPECT_TRUE(FAILED(another.Install(module, "KERNEL32.dll", "GetTickCount64", replacement)));
    EXPECT_EQ(hook.Uninstall(), S_OK);
    EXPECT_NE(GpReadClock(), kTestClock);
    EXPECT_EQ(hook.Uninstall(), S_FALSE);
}

struct ICalculation : IUnknown
{
    virtual int STDMETHODCALLTYPE Compute(int value) noexcept = 0;
    virtual int STDMETHODCALLTYPE Additional() noexcept = 0;
};

class Calculation final : public ICalculation
{
  public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** object) noexcept override
    {
        if (!object)
        {
            return E_POINTER;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() noexcept override
    {
        return 2;
    }
    ULONG STDMETHODCALLTYPE Release() noexcept override
    {
        return 1;
    }
    int STDMETHODCALLTYPE Compute(int value) noexcept override
    {
        return value + 7;
    }
    int STDMETHODCALLTYPE Additional() noexcept override
    {
        return 42;
    }
};

using Method = int(STDMETHODCALLTYPE*)(ICalculation*, int) noexcept;
void* g_originalMethod = nullptr;
int STDMETHODCALLTYPE ReplaceCompute(ICalculation* self, int value) noexcept
{
    GP_HOOK_GUARD("vtable");
    return reinterpret_cast<Method>(g_originalMethod)(self, value) + 100;
}

int STDMETHODCALLTYPE OtherCompute(ICalculation*, int) noexcept
{
    return -1;
}

// 经不透明接口调用，确保优化构建也读取真实的虚表槽。
__declspec(noinline) int Invoke(ICalculation* instance)
{
    return instance->Compute(3);
}

DWORD Protection(void* address)
{
    MEMORY_BASIC_INFORMATION page{};
    EXPECT_EQ(::VirtualQuery(address, &page, sizeof(page)), sizeof(page));
    return page.Protect;
}

TEST(VtableHookTest, SharedSlotCannotBecomeItsOwnOriginal)
{
    Calculation a;
    Calculation b;
    auto** table = *reinterpret_cast<void***>(&a);
    ASSERT_EQ(table, *reinterpret_cast<void***>(&b));
    const auto before = ResolveVtableMethod(&a, 3);
    ASSERT_TRUE(before.Ok());
    const auto protection = Protection(&table[3]);
    auto* replacement = reinterpret_cast<void*>(ReplaceCompute);
    VtableHook first;
    VtableHook second;
    ASSERT_EQ(first.Install(&a, 3, replacement, &g_originalMethod), S_OK);
    EXPECT_EQ(g_originalMethod, before.Value());
    EXPECT_EQ(Protection(&table[3]), protection);
    EXPECT_EQ(Invoke(&a), 110);
    EXPECT_EQ(Invoke(&b), 110);
    EXPECT_EQ(ResolveVtableMethod(&b, 3).ValueOr(nullptr), replacement);
    EXPECT_TRUE(FAILED(second.Install(&b, 3, replacement, &g_originalMethod)));
    void* other = nullptr;
    EXPECT_TRUE(FAILED(second.Install(&b, 3, reinterpret_cast<void*>(OtherCompute), &other)));
    EXPECT_EQ(other, nullptr);
    EXPECT_EQ(g_originalMethod, before.Value());
    EXPECT_EQ(Invoke(&a), 110);
    ASSERT_EQ(first.Uninstall(), S_OK);
    EXPECT_EQ(ResolveVtableMethod(&b, 3).ValueOr(nullptr), before.Value());
    EXPECT_EQ(Protection(&table[3]), protection);
    EXPECT_EQ(Invoke(&b), 10);
    ASSERT_EQ(second.Install(table, 3, replacement, &g_originalMethod), S_OK);
    EXPECT_EQ(Invoke(&a), 110);
    EXPECT_EQ(second.Uninstall(), S_OK);
    EXPECT_EQ(Invoke(&a), 10);
}

TEST(VtableHookTest, InvalidObjectsAndOverflowAreRejected)
{
    Calculation instance;
    void* bogusTable = reinterpret_cast<void*>(static_cast<uintptr_t>(1));
    EXPECT_TRUE(ResolveVtableMethod(nullptr, 3).Failed());
    EXPECT_TRUE(ResolveVtableMethod(bogusTable, 3).Failed());
    EXPECT_TRUE(ResolveVtableMethod(&bogusTable, 3).Failed());
    EXPECT_TRUE(ResolveVtableMethod(&instance, std::numeric_limits<size_t>::max()).Failed());
    auto* method = ResolveVtableMethod(&instance, 3).ValueOr(nullptr);
    ASSERT_NE(method, nullptr);
    void* original = nullptr;
    VtableHook hook;
    EXPECT_TRUE(FAILED(hook.Install(&instance, 3, method, &original)));
    EXPECT_TRUE(FAILED(hook.Install(&instance, 3, &original, &original)));
    EXPECT_EQ(original, nullptr);
    EXPECT_EQ(Invoke(&instance), 10);
}

volatile int g_offset = 19;
__declspec(noinline) int LocalFunction(int value) noexcept
{
    return value + g_offset;
}
auto* g_local = LocalFunction;
auto* volatile g_invokeLocal = LocalFunction;
int LocalHook(int value) noexcept
{
    GP_HOOK_GUARD("mixed");
    return g_local(value) + 100;
}
ULONGLONG WINAPI MixedClock() noexcept
{
    GP_HOOK_GUARD("mixed");
    return kTestClock;
}
int STDMETHODCALLTYPE MixedCompute(ICalculation* self, int value) noexcept
{
    GP_HOOK_GUARD("mixed");
    return reinterpret_cast<Method>(g_originalMethod)(self, value) + 100;
}

TEST(HookRegistryTest, MixedGroupValidatesAndRollsBackAllThreeKinds)
{
    Calculation instance;
    const auto module = ::GetModuleHandleW(L"gp_iat_target.dll");
    ASSERT_NE(module, nullptr);
    HookRegistry registry;
    void* savedClock = nullptr;
    g_originalMethod = nullptr;
    const auto method =
        VtableHookSpec{"method", &instance, 3, reinterpret_cast<void*>(MixedCompute), &g_originalMethod};
    const auto clock = IatHookSpec{
        "clock", module, "KERNEL32.dll", "GetTickCount64", reinterpret_cast<void*>(MixedClock), &savedClock};
    const auto local = MakeHook("local", g_local, LocalHook);
    const std::array<HookDefinition, 4> invalid{local, clock, method, method};
    EXPECT_TRUE(FAILED(registry.InstallGroup("mixed", invalid)));
    EXPECT_TRUE(registry.Snapshot().empty());
    EXPECT_EQ(savedClock, nullptr);
    EXPECT_EQ(g_originalMethod, nullptr);
    EXPECT_EQ(g_invokeLocal(3), 22);
    EXPECT_NE(GpReadClock(), kTestClock);
    EXPECT_EQ(Invoke(&instance), 10);

    const std::array<HookDefinition, 3> hooks{local, clock, method};
    // 只读映射可通过地址校验，却无法提升为可写；迫使前两次指针交换真正回滚。
    const wil::unique_handle mapping(
        ::CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 4096, nullptr));
    ASSERT_TRUE(mapping.is_valid());
    const wil::unique_mapview_ptr<void> writable(::MapViewOfFile(mapping.get(), FILE_MAP_WRITE, 0, 0, 0));
    const wil::unique_mapview_ptr<void> readOnly(::MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, 0));
    ASSERT_NE(writable.get(), nullptr);
    ASSERT_NE(readOnly.get(), nullptr);
    std::memcpy(writable.get(), *reinterpret_cast<void***>(&instance), 5 * sizeof(void*));
    void* untouched = nullptr;
    const VtableHookSpec locked{"locked", readOnly.get(), 3, reinterpret_cast<void*>(OtherCompute), &untouched};
    const std::array<HookDefinition, 4> lateFailure{local, clock, method, locked};
    EXPECT_TRUE(FAILED(registry.InstallGroup("mixed", lateFailure)));
    EXPECT_EQ(untouched, nullptr);
    EXPECT_EQ(savedClock, nullptr);
    EXPECT_EQ(g_originalMethod, nullptr);
    EXPECT_EQ(g_invokeLocal(3), 22);
    EXPECT_NE(GpReadClock(), kTestClock);
    EXPECT_EQ(Invoke(&instance), 10);

    ASSERT_EQ(registry.InstallGroup("mixed", hooks), S_OK);
    EXPECT_EQ(registry.Snapshot().size(), 3U);
    EXPECT_NE(savedClock, nullptr);
    EXPECT_EQ(g_invokeLocal(3), 122);
    EXPECT_EQ(GpReadClock(), kTestClock);
    EXPECT_EQ(Invoke(&instance), 110);
    VtableHook duplicate;
    EXPECT_TRUE(FAILED(duplicate.Install(&instance, 3, reinterpret_cast<void*>(OtherCompute), &g_originalMethod)));
    EXPECT_EQ(Invoke(&instance), 110);
    ASSERT_EQ(registry.UninstallGroup("mixed"), S_OK);
    EXPECT_EQ(g_invokeLocal(3), 22);
    EXPECT_NE(GpReadClock(), kTestClock);
    EXPECT_EQ(Invoke(&instance), 10);
}
} // namespace
