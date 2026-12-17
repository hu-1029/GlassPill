#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/ipc/shared_memory.h>
#include <gp/base/os/module.h>
#include <gp/base/pe/module_identity.h>
#include <gp/base/pe/symbol_cache.h>
#include <gp/base/pe/symbol_request.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/engine/hook/call_guard.h>
#include <gp/engine/hook/hook_registry.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/symbols/symbol_resolver.h>
#include <gp/services/symbol_resolver/request_processor.h>

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <objbase.h>
#include <span>
#include <string>
#include <thread>

extern "C" __declspec(dllimport) int PublicCompute() noexcept;

namespace
{
namespace fs = std::filesystem;
namespace hook = gp::engine::hook;
namespace host = gp::services::symbol_resolver;
namespace ids = gp::contracts::ids;
namespace ipc = gp::contracts::ipc;
namespace pe = gp::base::pe;
using namespace std::chrono_literals;
using gp::engine::runtime::EngineThread;
using gp::engine::symbols::ResolvedSymbol;
using gp::engine::symbols::SymbolRequirement;
using gp::engine::symbols::SymbolResolver;
using Source = ResolvedSymbol::Source;

constexpr wchar_t kModule[] = L"gp_hook_target.dll";
constexpr char kGroup[] = "hook_chain";
constexpr std::array kRequirements{
    SymbolRequirement{kModule, "InternalAdd", false},
    SymbolRequirement{kModule, "?Compute@Calculator@test_fixture@gp@@QEBAHH@Z", true},
};
using Addresses = std::array<void*, kRequirements.size()>;
using Add = int(int, int) noexcept;
Add* g_original = nullptr;

int AddHook(int lhs, int rhs) noexcept
{
    GP_HOOK_GUARD(kGroup);
    const auto original = std::atomic_ref(g_original).load(std::memory_order_acquire);
    return original(lhs, rhs) + 1000;
}

void Resolve(SymbolResolver& resolver, EngineThread& engine, Source expected, Addresses& addresses)
{
    // 回调中的名称视图只在回调期间有效。超时后迟到的回调仍持有自己的 promise。
    auto done = std::make_shared<std::promise<Addresses>>();
    auto future = done->get_future();
    resolver.ResolveAsync(kGroup, kRequirements, [done, &engine, expected](std::span<const ResolvedSymbol> results) {
        EXPECT_TRUE(engine.IsCurrentThread());
        EXPECT_EQ(results.size(), kRequirements.size());
        Addresses found{};
        if (results.size() == found.size())
        {
            for (size_t i = 0; i < found.size(); ++i)
            {
                EXPECT_EQ(results[i].symbol, kRequirements[i].symbol);
                EXPECT_EQ(results[i].source, expected) << results[i].symbol;
                found[i] = results[i].address;
            }
        }
        done->set_value(found);
    });
    ASSERT_EQ(future.wait_for(15s), std::future_status::ready);
    addresses = future.get();
    ASSERT_NE(addresses[0], nullptr);
    ASSERT_NE(addresses[1], nullptr);
    ASSERT_NE(addresses[0], addresses[1]);
}

void Stress(hook::HookRegistry& registry, std::span<const hook::HookSpec> hooks)
{
    using Clock = std::chrono::steady_clock;
    std::atomic<unsigned> plain{0};
    std::atomic<unsigned> hooked{0};
    std::atomic<unsigned> hookCalls{0};
    std::atomic<bool> invalid{false};
    std::array<std::jthread, 8> workers;
    for (auto& worker : workers)
    {
        worker = std::jthread([&](std::stop_token stop) {
            bool sawPlain = false;
            bool sawHook = false;
            while (!stop.stop_requested())
            {
                const int result = PublicCompute();
                if (result == 42)
                {
                    if (!sawPlain)
                    {
                        ++plain;
                        sawPlain = true;
                    }
                }
                else if (result == 1042)
                {
                    hookCalls.fetch_add(1U, std::memory_order_relaxed);
                    if (!sawHook)
                    {
                        ++hooked;
                        sawHook = true;
                    }
                }
                else
                {
                    invalid = true;
                }
                std::this_thread::yield();
            }
        });
    }

    const auto deadline = Clock::now() + 10s;
    const auto waitFor = [&](auto ready) {
        while (!ready() && Clock::now() < deadline)
        {
            std::this_thread::yield();
        }
        return ready();
    };
    ASSERT_TRUE(waitFor([&] { return plain.load() == workers.size(); }));
    for (int round = 0; round < 100; ++round)
    {
        SCOPED_TRACE(round);
        ASSERT_EQ(registry.InstallGroup(kGroup, hooks), S_OK);
        ASSERT_EQ(PublicCompute(), 1042);
        // 每轮至少有工作线程观察到挂钩结果，第一轮还要等齐全部八个线程。
        const auto before = hookCalls.load();
        ASSERT_TRUE(waitFor([&] { return hooked.load() == workers.size() && hookCalls.load() != before; }));
        ASSERT_EQ(registry.UninstallGroup(kGroup), S_OK);
        ASSERT_EQ(PublicCompute(), 42);
        ASSERT_LT(Clock::now(), deadline);
    }
    for (auto& worker : workers)
    {
        worker.request_stop();
    }
    for (auto& worker : workers)
    {
        worker.join();
    }
    EXPECT_FALSE(invalid.load());
    EXPECT_EQ(hook::CallGuard::ActiveCount(kGroup), 0U);
    EXPECT_TRUE(registry.Snapshot().empty());
    EXPECT_EQ(PublicCompute(), 42);
}

TEST(HookChain, ResolvePrivateSymbolsHookCacheAndStress)
{
    ASSERT_EQ(PublicCompute(), 42);
    const HMODULE module = ::GetModuleHandleW(kModule);
    ASSERT_NE(module, nullptr);
    ASSERT_EQ(::GetProcAddress(module, "InternalAdd"), nullptr);
    ASSERT_EQ(::GetProcAddress(module, kRequirements[1].symbol.data()), nullptr);
    const auto image = pe::PeImage::FromModule(module);
    ASSERT_TRUE(image.Ok());
    const auto identity = pe::ComputeIdentity(image.Value(), kModule);
    ASSERT_TRUE(identity.Ok());
    const auto bin = gp::base::os::GetModuleDirectory(module);
    ASSERT_TRUE(bin.Ok());

    GUID guid{};
    ASSERT_EQ(::CoCreateGuid(&guid), S_OK);
    const std::wstring prefix = L"HookChain." + gp::base::core::FormatGuid(guid) + L".";
    const auto root = fs::temp_directory_path() / (prefix + L"tmp");
    ASSERT_TRUE(fs::create_directory(root));
    GP_SCOPE_EXIT
    {
        std::error_code error;
        fs::remove_all(root, error);
        EXPECT_FALSE(error) << error.message();
    };

    host::ProcessorPaths paths;
    paths.localSymbolStore = (root / ids::kSymbolsFolder).wstring();
    paths.cacheFilePath = (root / ids::kSymbolCacheFile).wstring();
    paths.requestFilePath = (root / ids::kSymbolRequestFile).wstring();
    paths.symbolServer.clear(); // 预置失败时也禁止回退到网络。
    const auto pdb = host::BuildLocalPdbPath(identity.Value(), paths.localSymbolStore);
    ASSERT_TRUE(pdb.Ok());
    ASSERT_TRUE(fs::create_directories(fs::path(pdb.Value()).parent_path()));
    ASSERT_TRUE(fs::copy_file(fs::path(bin.Value()) / L"gp_hook_target.pdb", pdb.Value()));

    std::wstring sectionName = ids::kSharedStateName;
    sectionName.insert(sectionName.find(L'\\') + 1U, prefix);
    auto state = gp::base::ipc::SharedSection<ipc::SharedStateV1>::CreateOrOpen(sectionName, ipc::kSharedStateMagic,
                                                                                ipc::kSharedStateVersion);
    ASSERT_TRUE(state.Ok());
    auto& hostState = state.Value().Get()->host;
    hostState.hostPid = ::GetCurrentProcessId();

    host::RequestProcessor processor;
    ASSERT_EQ(processor.Start(paths, host::ProcessorEventNames::WithPrefix(prefix)), S_OK);
    EngineThread engine;
    ASSERT_EQ(engine.Start(), S_OK);
    hook::HookRegistry registry;
    const std::array hooks{hook::MakeHook("InternalAdd", g_original, AddHook)};
    {
        SymbolResolver resolver(engine, {root.wstring(), prefix, 10000U});
        Addresses first{};
        ASSERT_NO_FATAL_FAILURE(Resolve(resolver, engine, Source::HostResolved, first));
        processor.Stop();

        const auto cache = pe::SymbolCache::Load(paths.cacheFilePath);
        ASSERT_EQ(cache.LastLoadStatus(), pe::CacheLoadStatus::Ok);
        for (size_t i = 0; i < first.size(); ++i)
        {
            const auto rva = cache.Lookup(identity.Value().ToCacheKey(), kRequirements[i].symbol);
            ASSERT_TRUE(rva.has_value());
            ASSERT_TRUE(image.Value().IsExecutableRva(*rva));
            ASSERT_EQ(reinterpret_cast<uintptr_t>(first[i]), reinterpret_cast<uintptr_t>(module) + *rva);
        }

        g_original = reinterpret_cast<Add*>(first[0]);
        ASSERT_EQ(registry.InstallGroup(kGroup, hooks), S_OK);
        ASSERT_EQ(PublicCompute(), 1042);

        // 宿主已退出，第二次必须只读磁盘缓存，不得再次排队。
        std::atomic_ref<uint32_t>(hostState.hostPid).store(0U);
        Addresses cached{};
        ASSERT_NO_FATAL_FAILURE(Resolve(resolver, engine, Source::Cache, cached));
        EXPECT_EQ(cached, first);
        const auto pending = pe::ReadRequests(paths.requestFilePath);
        ASSERT_TRUE(pending.Ok());
        EXPECT_TRUE(pending.Value().empty());
        ASSERT_EQ(registry.UninstallGroup(kGroup), S_OK);
        ASSERT_EQ(PublicCompute(), 42);
    }
    ASSERT_EQ(engine.Stop(5000U), S_OK);
    Stress(registry, hooks);
}
} // namespace
