#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/ipc/shared_memory.h>
#include <gp/base/os/module.h>
#include <gp/base/os/paths.h>
#include <gp/base/pe/module_identity.h>
#include <gp/base/pe/pe_image.h>
#include <gp/base/pe/symbol_cache.h>
#include <gp/base/pe/symbol_request.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/protocol.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/runtime/service_registry.h>
#include <gp/engine/symbols/requirement.h>
#include <gp/engine/symbols/symbol_resolver.h>

#include <gtest/gtest.h>
#include <wil/resource.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <objbase.h>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{

namespace ids = gp::contracts::ids;
namespace ipc = gp::contracts::ipc;
namespace pe = gp::base::pe;

using gp::base::core::FormatGuid;
using gp::base::core::MakeScopeExit;
using gp::base::ipc::NamedEvent;
using gp::base::ipc::SharedSection;
using gp::base::ipc::WaitAny;
using gp::base::ipc::WaitResult;
using gp::base::os::EnsureDirectory;
using gp::base::os::GetModuleDirectory;
using gp::base::os::GetModulePath;
using gp::base::os::JoinPath;
using gp::engine::runtime::EngineThread;
using gp::engine::runtime::ServiceRegistry;
using gp::engine::symbols::PatternFallback;
using gp::engine::symbols::ResolvedSymbol;
using gp::engine::symbols::SymbolRequirement;
using gp::engine::symbols::SymbolResolver;
using gp::engine::symbols::SymbolResolverOptions;

using FnGetTargetAddress = const void*(WINAPI*)() noexcept;

struct CapturedResolvedSymbol
{
    std::string symbol;
    void* address = nullptr;
    ResolvedSymbol::Source source = ResolvedSymbol::Source::NotFound;
};

struct CallbackCapture
{
    DWORD callbackThreadId = 0U;
    std::vector<CapturedResolvedSymbol> symbols;
};

std::wstring MakeUniqueToken()
{
    GUID guid = {};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    return FormatGuid(guid);
}

std::wstring PrefixedObjectName(std::wstring_view prefix, std::wstring_view baseName)
{
    std::wstring result(baseName);
    const size_t slashPos = result.find(L'\\');
    if (slashPos != std::wstring::npos)
    {
        result.insert(slashPos + 1U, prefix);
    }
    else
    {
        result.insert(0U, prefix);
    }
    return result;
}

uint32_t ComputeRva(HMODULE moduleHandle, const void* targetAddress)
{
    const uintptr_t base = reinterpret_cast<uintptr_t>(moduleHandle);
    const uintptr_t target = reinterpret_cast<uintptr_t>(targetAddress);
    EXPECT_GT(target, base);
    return static_cast<uint32_t>(target - base);
}

std::wstring ComputeLoadedModuleCacheKey(HMODULE moduleHandle)
{
    const auto pathRes = GetModulePath(moduleHandle);
    EXPECT_TRUE(pathRes.Ok());
    const auto peRes = pe::PeImage::FromModule(moduleHandle);
    EXPECT_TRUE(peRes.Ok());
    const auto idRes = pe::ComputeIdentity(peRes.Value(), pathRes.Value());
    EXPECT_TRUE(idRes.Ok());
    return idRes.Value().ToCacheKey();
}

// 模拟宿主进程符号解析服务的测试线程：等待请求事件 -> 读取请求文件 -> 写入预设缓存 -> 清空请求并发响应事件。
class FakeSymbolHost
{
  public:
    using ResolverFn = std::function<std::optional<uint32_t>(const pe::SymbolRequest&)>;

    FakeSymbolHost(std::wstring cacheDir, std::wstring objectPrefix, ResolverFn resolver, bool sendResponse = true,
                   uint32_t responseDelayMs = 0U)
        : m_cachePath(JoinPath(cacheDir, ids::kSymbolCacheFile)),
          m_requestPath(JoinPath(cacheDir, ids::kSymbolRequestFile)),
          m_cacheMutexName(PrefixedObjectName(objectPrefix, ids::kSymbolCacheMutex)),
          m_requestMutexName(PrefixedObjectName(objectPrefix, ids::kSymbolRequestMutex)),
          m_resolver(std::move(resolver)), m_sendResponse(sendResponse), m_responseDelayMs(responseDelayMs)
    {
        EXPECT_TRUE(EnsureDirectory(cacheDir).Ok());

        auto reqEvt = NamedEvent::Create(PrefixedObjectName(objectPrefix, ids::kSymbolRequestEvent));
        auto respEvt = NamedEvent::Create(PrefixedObjectName(objectPrefix, ids::kSymbolResponseEvent));
        InitEvents(std::move(reqEvt), std::move(respEvt));

        m_stopEvent.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
        EXPECT_NE(m_stopEvent.get(), nullptr);

        m_worker = std::thread([this]() { RunLoop(); });
    }

    ~FakeSymbolHost() noexcept
    {
        Stop();
    }

    void Stop() noexcept
    {
        if (m_stopEvent)
        {
            ::SetEvent(m_stopEvent.get());
        }
        if (m_worker.joinable())
        {
            m_worker.join();
        }
    }

    [[nodiscard]] uint32_t WakeCount() const noexcept
    {
        return m_wakeCount.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::vector<pe::SymbolRequest> ObservedRequests() const
    {
        const std::lock_guard lock(m_mutex);
        return m_observedRequests;
    }

    [[nodiscard]] bool WaitForWakeCount(uint32_t expectedCount, DWORD timeoutMs = 5000U) const
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (WakeCount() >= expectedCount)
            {
                return true;
            }
            ::Sleep(10U);
        }
        return WakeCount() >= expectedCount;
    }

  private:
    void InitEvents(gp::Result<NamedEvent>&& reqEvt, gp::Result<NamedEvent>&& respEvt)
    {
        EXPECT_TRUE(reqEvt.Ok());
        EXPECT_TRUE(respEvt.Ok());
        if (reqEvt.Ok())
        {
            m_requestEvent = std::move(reqEvt).Value();
        }
        if (respEvt.Ok())
        {
            m_responseEvent = std::move(respEvt).Value();
        }
    }

    void RunLoop()
    {
        const std::array<HANDLE, 2> handles = {m_stopEvent.get(), m_requestEvent.Get()};
        for (;;)
        {
            DWORD signaledIndex = MAXDWORD;
            const WaitResult waitRes = WaitAny(handles, INFINITE, &signaledIndex);
            if (waitRes != WaitResult::Signaled || signaledIndex == 0U)
            {
                return;
            }

            const auto reqRes = pe::ReadRequests(m_requestPath, m_requestMutexName);
            if (reqRes.Ok())
            {
                const auto& batch = reqRes.Value();
                {
                    const std::lock_guard lock(m_mutex);
                    m_observedRequests.insert(m_observedRequests.end(), batch.begin(), batch.end());
                }

                if (m_sendResponse)
                {
                    if (m_responseDelayMs > 0U)
                    {
                        if (::WaitForSingleObject(m_stopEvent.get(), m_responseDelayMs) == WAIT_OBJECT_0)
                        {
                            return;
                        }
                    }

                    pe::SymbolCache cache = pe::SymbolCache::Load(m_cachePath);
                    for (const auto& item : batch)
                    {
                        if (m_resolver)
                        {
                            const auto rvaOpt = m_resolver(item);
                            if (rvaOpt.has_value())
                            {
                                EXPECT_TRUE(SUCCEEDED(cache.Insert(item.cacheKey, item.symbolName, *rvaOpt)));
                            }
                        }
                    }
                    EXPECT_TRUE(SUCCEEDED(cache.Save(m_cachePath, m_cacheMutexName)));
                    EXPECT_TRUE(SUCCEEDED(pe::ClearRequests(m_requestPath, m_requestMutexName)));
                    EXPECT_TRUE(SUCCEEDED(m_responseEvent.Set()));
                }
            }

            m_wakeCount.fetch_add(1U, std::memory_order_release);
        }
    }

    std::wstring m_cachePath;
    std::wstring m_requestPath;
    std::wstring m_cacheMutexName;
    std::wstring m_requestMutexName;
    ResolverFn m_resolver;
    bool m_sendResponse = true;
    uint32_t m_responseDelayMs = 0U;

    NamedEvent m_requestEvent;
    NamedEvent m_responseEvent;
    wil::unique_handle m_stopEvent;
    std::thread m_worker;

    mutable std::mutex m_mutex;
    std::vector<pe::SymbolRequest> m_observedRequests;
    std::atomic<uint32_t> m_wakeCount{0U};
};

class SymbolResolverTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        const std::wstring token = MakeUniqueToken();
        m_objectPrefix = L"SymTest." + token + L".";

        wchar_t tempBuf[MAX_PATH + 1] = {};
        const DWORD tempLen = ::GetTempPathW(MAX_PATH + 1U, tempBuf);
        ASSERT_GT(tempLen, 0U);
        m_tempDir = JoinPath(std::wstring_view(tempBuf, tempLen), L"GlassPill.SymTest." + token);
        ASSERT_TRUE(EnsureDirectory(m_tempDir).Ok());

        const auto binDirRes = GetModuleDirectory(nullptr);
        ASSERT_TRUE(binDirRes.Ok());
        m_fixtureDllPath = JoinPath(binDirRes.Value(), L"gp_symbol_target.dll");
        ASSERT_TRUE(std::filesystem::exists(m_fixtureDllPath));

        ASSERT_EQ(m_engineThread.Start(), S_OK);
        ASSERT_EQ(m_engineThread.InvokeSync([this]() { m_engineThreadId = ::GetCurrentThreadId(); }, 3000U), S_OK);
        ASSERT_NE(m_engineThreadId, 0U);
        ASSERT_NE(m_engineThreadId, ::GetCurrentThreadId());
    }

    void TearDown() override
    {
        (void)m_engineThread.Stop(3000U);
        std::error_code ec;
        std::filesystem::remove_all(m_tempDir, ec);
    }

    SymbolResolverOptions MakeOptions(uint32_t timeoutMs = 5000U) const
    {
        SymbolResolverOptions opts;
        opts.cacheDirectory = m_tempDir;
        opts.objectNamePrefix = m_objectPrefix;
        opts.responseTimeoutMs = timeoutMs;
        return opts;
    }

    SharedSection<ipc::SharedStateV1> CreateSharedState(uint32_t hostPid) const
    {
        auto secRes = SharedSection<ipc::SharedStateV1>::CreateOrOpen(
            PrefixedObjectName(m_objectPrefix, ids::kSharedStateName), ipc::kSharedStateMagic,
            ipc::kSharedStateVersion);
        EXPECT_TRUE(secRes.Ok());
        auto section = std::move(secRes).Value();
        if (section.IsValid())
        {
            auto& host = section.Get()->host;
            std::atomic_ref<uint64_t> seq(host.commandSeq);
            seq.store(1ULL, std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acq_rel);
            std::atomic_ref<uint32_t>(host.hostPid).store(hostPid, std::memory_order_relaxed);
            seq.store(2ULL, std::memory_order_release);
        }
        return section;
    }

    static FnGetTargetAddress RequireExport(HMODULE dll, const char* exportName)
    {
        const FARPROC proc = ::GetProcAddress(dll, exportName);
        EXPECT_NE(proc, nullptr);
        return reinterpret_cast<FnGetTargetAddress>(proc);
    }

    std::wstring m_objectPrefix;
    std::wstring m_tempDir;
    std::wstring m_fixtureDllPath;
    EngineThread m_engineThread;
    DWORD m_engineThreadId = 0U;
};

TEST_F(SymbolResolverTest, CacheHitResolvesOnEngineThreadWithCacheSource)
{
    wil::unique_hmodule dll(::LoadLibraryW(m_fixtureDllPath.c_str()));
    ASSERT_NE(dll.get(), nullptr);

    const void* expectedAddr = RequireExport(dll.get(), "GpGetRealFunctionAddress")();
    ASSERT_NE(expectedAddr, nullptr);
    const uint32_t funcRva = ComputeRva(dll.get(), expectedAddr);
    const std::wstring cacheKey = ComputeLoadedModuleCacheKey(dll.get());
    ASSERT_FALSE(cacheKey.empty());

    pe::SymbolCache presetCache;
    ASSERT_EQ(presetCache.Insert(cacheKey, "InternalSampleCompute", funcRva), S_OK);
    ASSERT_EQ(presetCache.Save(JoinPath(m_tempDir, ids::kSymbolCacheFile)), S_OK);

    // 验证作为引擎服务注册到 ServiceRegistry 的使用方式
    ServiceRegistry services;
    services.Register(std::make_shared<SymbolResolver>(m_engineThread, MakeOptions()));
    auto& resolver = services.Require<SymbolResolver>();

    std::promise<CallbackCapture> donePromise;
    auto doneFuture = donePromise.get_future();

    {
        // 使用栈上局部临时字符串验证 ResolveAsync 返回前已完成深拷贝
        std::wstring moduleName = L"gp_symbol_target.dll";
        std::string symbolName = "InternalSampleCompute";
        const std::array<SymbolRequirement, 1> reqs = {
            SymbolRequirement{moduleName, symbolName, false, {}, false},
        };

        resolver.ResolveAsync("test.cache_hit", reqs,
                              [&donePromise](std::span<const ResolvedSymbol> resolved) {
                                  CallbackCapture cap;
                                  cap.callbackThreadId = ::GetCurrentThreadId();
                                  for (const auto& item : resolved)
                                  {
                                      cap.symbols.push_back({std::string(item.symbol), item.address, item.source});
                                  }
                                  donePromise.set_value(std::move(cap));
                              });
    }

    ASSERT_EQ(doneFuture.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    const CallbackCapture capture = doneFuture.get();
    EXPECT_EQ(capture.callbackThreadId, m_engineThreadId);
    ASSERT_EQ(capture.symbols.size(), 1U);
    EXPECT_EQ(capture.symbols[0].symbol, "InternalSampleCompute");
    EXPECT_EQ(capture.symbols[0].address, expectedAddr);
    EXPECT_EQ(capture.symbols[0].source, ResolvedSymbol::Source::Cache);
}

TEST_F(SymbolResolverTest, CacheMissResolvedByFakeHostReturnsHostResolvedThenCaches)
{
    wil::unique_hmodule dll(::LoadLibraryW(m_fixtureDllPath.c_str()));
    ASSERT_NE(dll.get(), nullptr);

    const void* expectedFuncAddr = RequireExport(dll.get(), "GpGetRealFunctionAddress")();
    const void* expectedPatternAddr = RequireExport(dll.get(), "GpGetPatternTargetAddress")();
    const uint32_t funcRva = ComputeRva(dll.get(), expectedFuncAddr);
    const uint32_t patternRva = ComputeRva(dll.get(), expectedPatternAddr);
    const std::wstring expectedCacheKey = ComputeLoadedModuleCacheKey(dll.get());

    auto sharedState = CreateSharedState(::GetCurrentProcessId());

    FakeSymbolHost fakeHost(
        m_tempDir, m_objectPrefix,
        [&](const pe::SymbolRequest& req) -> std::optional<uint32_t> {
            EXPECT_EQ(req.cacheKey, expectedCacheKey);
            EXPECT_FALSE(req.modulePath.empty());
            if (req.symbolName == "InternalSampleCompute")
            {
                return funcRva;
            }
            if (req.symbolName == "?DecoratedTarget@@YAHH@Z")
            {
                return patternRva;
            }
            return std::nullopt;
        });

    SymbolResolver resolver(m_engineThread, MakeOptions());

    // 第一轮：缓存未命中 -> 唤醒假宿主 -> Source::HostResolved（可选符号未找到标为 NotFound）
    {
        std::promise<CallbackCapture> donePromise;
        auto doneFuture = donePromise.get_future();

        const std::array<SymbolRequirement, 3> reqs = {
            SymbolRequirement{L"gp_symbol_target.dll", "InternalSampleCompute", false, {}, false},
            SymbolRequirement{L"gp_symbol_target.dll", "?DecoratedTarget@@YAHH@Z", true, {}, false},
            SymbolRequirement{L"gp_symbol_target.dll", "OptionalAbsentSymbol", false, {}, true},
        };

        resolver.ResolveAsync("test.host_resolved", reqs,
                              [&donePromise](std::span<const ResolvedSymbol> resolved) {
                                  CallbackCapture cap;
                                  cap.callbackThreadId = ::GetCurrentThreadId();
                                  for (const auto& item : resolved)
                                  {
                                      cap.symbols.push_back({std::string(item.symbol), item.address, item.source});
                                  }
                                  donePromise.set_value(std::move(cap));
                              });

        ASSERT_EQ(doneFuture.wait_for(std::chrono::seconds(5)), std::future_status::ready);
        const CallbackCapture capture = doneFuture.get();
        EXPECT_EQ(capture.callbackThreadId, m_engineThreadId);
        ASSERT_EQ(capture.symbols.size(), 3U);

        EXPECT_EQ(capture.symbols[0].symbol, "InternalSampleCompute");
        EXPECT_EQ(capture.symbols[0].address, expectedFuncAddr);
        EXPECT_EQ(capture.symbols[0].source, ResolvedSymbol::Source::HostResolved);

        EXPECT_EQ(capture.symbols[1].symbol, "?DecoratedTarget@@YAHH@Z");
        EXPECT_EQ(capture.symbols[1].address, expectedPatternAddr);
        EXPECT_EQ(capture.symbols[1].source, ResolvedSymbol::Source::HostResolved);

        EXPECT_EQ(capture.symbols[2].symbol, "OptionalAbsentSymbol");
        EXPECT_EQ(capture.symbols[2].address, nullptr);
        EXPECT_EQ(capture.symbols[2].source, ResolvedSymbol::Source::NotFound);
    }

    fakeHost.Stop();
    const uint32_t wakesBeforeSecondCall = fakeHost.WakeCount();
    EXPECT_EQ(wakesBeforeSecondCall, 1U);

    // 第二轮：假宿主已停止，相同符号直接命中新写入的本地缓存（Source::Cache）
    {
        std::promise<CallbackCapture> donePromise;
        auto doneFuture = donePromise.get_future();

        const std::array<SymbolRequirement, 1> reqs = {
            SymbolRequirement{L"gp_symbol_target.dll", "InternalSampleCompute", false, {}, false},
        };

        resolver.ResolveAsync("test.second_hit", reqs,
                              [&donePromise](std::span<const ResolvedSymbol> resolved) {
                                  CallbackCapture cap;
                                  cap.callbackThreadId = ::GetCurrentThreadId();
                                  for (const auto& item : resolved)
                                  {
                                      cap.symbols.push_back({std::string(item.symbol), item.address, item.source});
                                  }
                                  donePromise.set_value(std::move(cap));
                              });

        ASSERT_EQ(doneFuture.wait_for(std::chrono::seconds(5)), std::future_status::ready);
        const CallbackCapture capture = doneFuture.get();
        EXPECT_EQ(capture.callbackThreadId, m_engineThreadId);
        ASSERT_EQ(capture.symbols.size(), 1U);
        EXPECT_EQ(capture.symbols[0].address, expectedFuncAddr);
        EXPECT_EQ(capture.symbols[0].source, ResolvedSymbol::Source::Cache);
    }
}

TEST_F(SymbolResolverTest, HostTimeoutProducesNotFound)
{
    wil::unique_hmodule dll(::LoadLibraryW(m_fixtureDllPath.c_str()));
    ASSERT_NE(dll.get(), nullptr);

    auto sharedState = CreateSharedState(::GetCurrentProcessId());

    // 假宿主接收请求事件但不发送响应事件，模拟宿主下载/解析超时（测试超时设为 500 ms）
    FakeSymbolHost silentHost(m_tempDir, m_objectPrefix, {}, false);
    SymbolResolver resolver(m_engineThread, MakeOptions(500U));

    std::promise<CallbackCapture> donePromise;
    auto doneFuture = donePromise.get_future();
    const auto startTime = std::chrono::steady_clock::now();

    const std::array<SymbolRequirement, 1> reqs = {
        SymbolRequirement{L"gp_symbol_target.dll", "UnresolvedTimeoutSymbol", false, {}, false},
    };

    resolver.ResolveAsync("test.timeout", reqs,
                          [&donePromise](std::span<const ResolvedSymbol> resolved) {
                              CallbackCapture cap;
                              cap.callbackThreadId = ::GetCurrentThreadId();
                              for (const auto& item : resolved)
                              {
                                  cap.symbols.push_back({std::string(item.symbol), item.address, item.source});
                              }
                              donePromise.set_value(std::move(cap));
                          });

    ASSERT_EQ(doneFuture.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();

    const CallbackCapture capture = doneFuture.get();
    EXPECT_EQ(capture.callbackThreadId, m_engineThreadId);
    EXPECT_GE(elapsedMs, 350);
    EXPECT_GE(silentHost.WakeCount(), 1U);
    ASSERT_EQ(capture.symbols.size(), 1U);
    EXPECT_EQ(capture.symbols[0].symbol, "UnresolvedTimeoutSymbol");
    EXPECT_EQ(capture.symbols[0].address, nullptr);
    EXPECT_EQ(capture.symbols[0].source, ResolvedSymbol::Source::NotFound);
}

TEST_F(SymbolResolverTest, PatternFallbackResolvesKnownSequenceAndStillRequestsHostForNextTime)
{
    wil::unique_hmodule dll(::LoadLibraryW(m_fixtureDllPath.c_str()));
    ASSERT_NE(dll.get(), nullptr);

    const void* expectedPatternTarget = RequireExport(dll.get(), "GpGetPatternTargetAddress")();
    ASSERT_NE(expectedPatternTarget, nullptr);
    const uint32_t patternTargetRva = ComputeRva(dll.get(), expectedPatternTarget);

    const auto peRes = pe::PeImage::FromModule(dll.get());
    ASSERT_TRUE(peRes.Ok());
    const uint16_t currentMachine = peRes.Value().Machine();

    auto sharedState = CreateSharedState(::GetCurrentProcessId());

    // 假宿主带 120ms 延迟写回缓存，验证特征码命中时先立即回调而不阻塞等待宿主，且后台仍向宿主发请求以便下次走缓存
    FakeSymbolHost delayedHost(
        m_tempDir, m_objectPrefix,
        [patternTargetRva](const pe::SymbolRequest&) -> std::optional<uint32_t> { return patternTargetRva; }, true,
        120U);

    SymbolResolver resolver(m_engineThread, MakeOptions());

    // 规则 1：首条为非唯一重复特征码（命中 2 次，应被跳过），次条为带 -4 偏移的唯一字节序列
    const std::array<PatternFallback, 2> directFallbacks = {
        PatternFallback{currentMachine, "D0 66 77 88 99 AA", 0, PatternFallback::Resolve::None},
        PatternFallback{currentMachine, "59 C3 13 37 42 89 AB CD EF", -4, PatternFallback::Resolve::None},
    };

    // 规则 2：同时提供 x64 Rel32 与 ARM64 Arm64Bl 相对跳转规则，自动按模块架构过滤并还原至入口偏移 0
    const std::array<PatternFallback, 2> branchFallbacks = {
        PatternFallback{IMAGE_FILE_MACHINE_AMD64, "E8 ?? ?? ?? ?? 9D E4 6B 2C 81 F3 3A", 0,
                        PatternFallback::Resolve::Rel32},
        PatternFallback{IMAGE_FILE_MACHINE_ARM64, "F9 FF FF 97 74 C1 38 D2", 0, PatternFallback::Resolve::Arm64Bl},
    };

    std::promise<CallbackCapture> donePromise;
    auto doneFuture = donePromise.get_future();

    const std::array<SymbolRequirement, 2> reqs = {
        SymbolRequirement{L"gp_symbol_target.dll", "PatternDirectSymbol", false, directFallbacks, false},
        SymbolRequirement{L"gp_symbol_target.dll", "PatternBranchSymbol", false, branchFallbacks, false},
    };

    resolver.ResolveAsync("test.pattern", reqs,
                          [&donePromise](std::span<const ResolvedSymbol> resolved) {
                              CallbackCapture cap;
                              cap.callbackThreadId = ::GetCurrentThreadId();
                              for (const auto& item : resolved)
                              {
                                  cap.symbols.push_back({std::string(item.symbol), item.address, item.source});
                              }
                              donePromise.set_value(std::move(cap));
                          });

    ASSERT_EQ(doneFuture.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    const CallbackCapture capture = doneFuture.get();
    EXPECT_EQ(capture.callbackThreadId, m_engineThreadId);
    ASSERT_EQ(capture.symbols.size(), 2U);

    EXPECT_EQ(capture.symbols[0].address, expectedPatternTarget);
    EXPECT_EQ(capture.symbols[0].source, ResolvedSymbol::Source::Pattern);

    EXPECT_EQ(capture.symbols[1].address, expectedPatternTarget);
    EXPECT_EQ(capture.symbols[1].source, ResolvedSymbol::Source::Pattern);

    // 验证后台依然向宿主发出了符号预热请求，宿主完成后下次请求直接命中 Source::Cache
    ASSERT_TRUE(delayedHost.WaitForWakeCount(1U));
    delayedHost.Stop();

    std::promise<CallbackCapture> cachedPromise;
    auto cachedFuture = cachedPromise.get_future();
    resolver.ResolveAsync("test.pattern_cached", reqs,
                          [&cachedPromise](std::span<const ResolvedSymbol> resolved) {
                              CallbackCapture cap;
                              cap.callbackThreadId = ::GetCurrentThreadId();
                              for (const auto& item : resolved)
                              {
                                  cap.symbols.push_back({std::string(item.symbol), item.address, item.source});
                              }
                              cachedPromise.set_value(std::move(cap));
                          });

    ASSERT_EQ(cachedFuture.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    const CallbackCapture cachedCapture = cachedFuture.get();
    ASSERT_EQ(cachedCapture.symbols.size(), 2U);
    EXPECT_EQ(cachedCapture.symbols[0].address, expectedPatternTarget);
    EXPECT_EQ(cachedCapture.symbols[0].source, ResolvedSymbol::Source::Cache);
    EXPECT_EQ(cachedCapture.symbols[1].address, expectedPatternTarget);
    EXPECT_EQ(cachedCapture.symbols[1].source, ResolvedSymbol::Source::Cache);
}

TEST_F(SymbolResolverTest, CachedAddressOutsideExecutableSectionIsInvalidatedAndDeleted)
{
    wil::unique_hmodule dll(::LoadLibraryW(m_fixtureDllPath.c_str()));
    ASSERT_NE(dll.get(), nullptr);

    const void* nonExecDataAddr = RequireExport(dll.get(), "GpGetNonExecutableDataAddress")();
    const void* realFuncAddr = RequireExport(dll.get(), "GpGetRealFunctionAddress")();
    ASSERT_NE(nonExecDataAddr, nullptr);
    ASSERT_NE(realFuncAddr, nullptr);

    const uint32_t nonExecRva = ComputeRva(dll.get(), nonExecDataAddr);
    const uint32_t validExecRva = ComputeRva(dll.get(), realFuncAddr);
    const std::wstring targetCacheKey = ComputeLoadedModuleCacheKey(dll.get());
    const std::wstring unrelatedKey = L"unrelated.dll|8664|12345678|00010000|00112233445566778899AABBCCDDEEFF1";
    const std::wstring cacheFilePath = JoinPath(m_tempDir, ids::kSymbolCacheFile);

    // 预写入指向 .rdata 只读数据节（非可执行节）的脏 RVA，以及同模块的另一条目与无关模块条目
    pe::SymbolCache poisonedCache;
    ASSERT_EQ(poisonedCache.Insert(targetCacheKey, "PoisonedDataSymbol", nonExecRva), S_OK);
    ASSERT_EQ(poisonedCache.Insert(targetCacheKey, "SiblingValidSymbol", validExecRva), S_OK);
    ASSERT_EQ(poisonedCache.Insert(unrelatedKey, "UnrelatedSymbol", 0x1000U), S_OK);
    ASSERT_EQ(poisonedCache.Save(cacheFilePath), S_OK);

    // 令宿主离线（hostPid = 0），验证脏缓存被拒绝并从磁盘删除该模块的缓存项（不被宿主重新写入掩盖）
    auto sharedState = CreateSharedState(0U);
    SymbolResolver resolver(m_engineThread, MakeOptions());

    std::promise<CallbackCapture> donePromise;
    auto doneFuture = donePromise.get_future();

    const std::array<SymbolRequirement, 1> reqs = {
        SymbolRequirement{L"gp_symbol_target.dll", "PoisonedDataSymbol", false, {}, false},
    };

    resolver.ResolveAsync("test.invalid_cache", reqs,
                          [&donePromise](std::span<const ResolvedSymbol> resolved) {
                              CallbackCapture cap;
                              cap.callbackThreadId = ::GetCurrentThreadId();
                              for (const auto& item : resolved)
                              {
                                  cap.symbols.push_back({std::string(item.symbol), item.address, item.source});
                              }
                              donePromise.set_value(std::move(cap));
                          });

    ASSERT_EQ(doneFuture.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    const CallbackCapture capture = doneFuture.get();
    EXPECT_EQ(capture.callbackThreadId, m_engineThreadId);
    ASSERT_EQ(capture.symbols.size(), 1U);
    EXPECT_EQ(capture.symbols[0].address, nullptr);
    EXPECT_EQ(capture.symbols[0].source, ResolvedSymbol::Source::NotFound);

    // 验证磁盘缓存中该污染模块的所有条目均已被删除，而无关模块条目完好保留
    const pe::SymbolCache reloaded = pe::SymbolCache::Load(cacheFilePath);
    EXPECT_FALSE(reloaded.Lookup(targetCacheKey, "PoisonedDataSymbol").has_value());
    EXPECT_FALSE(reloaded.Lookup(targetCacheKey, "SiblingValidSymbol").has_value());
    EXPECT_EQ(reloaded.Lookup(unrelatedKey, "UnrelatedSymbol"), std::optional<uint32_t>{0x1000U});
}

TEST_F(SymbolResolverTest, DelayedDllLoadTriggersLdrNotificationAndResolvesCorrectly)
{
    // 复制测试 DLL 为唯一新文件名，确保测试开始前当前进程绝对未加载该模块
    const std::wstring delayedDllName = L"gp_delayed_target_" + MakeUniqueToken() + L".dll";
    const std::wstring delayedDllPath = JoinPath(m_tempDir, delayedDllName);
    std::filesystem::copy_file(m_fixtureDllPath, delayedDllPath, std::filesystem::copy_options::overwrite_existing);
    ASSERT_EQ(::GetModuleHandleW(delayedDllName.c_str()), nullptr);

    auto sharedState = CreateSharedState(::GetCurrentProcessId());

    FakeSymbolHost fakeHost(
        m_tempDir, m_objectPrefix,
        [&delayedDllName](const pe::SymbolRequest& req) -> std::optional<uint32_t> {
            const HMODULE loadedMod = ::GetModuleHandleW(delayedDllName.c_str());
            EXPECT_NE(loadedMod, nullptr);
            if (loadedMod != nullptr && req.symbolName == "DelayedSampleFunction")
            {
                const void* funcAddr = RequireExport(loadedMod, "GpGetRealFunctionAddress")();
                return ComputeRva(loadedMod, funcAddr);
            }
            return std::nullopt;
        });

    SymbolResolver resolver(m_engineThread, MakeOptions());

    std::promise<CallbackCapture> donePromise;
    auto doneFuture = donePromise.get_future();

    // 1. 先在模块尚未加载时发起符号解析请求
    const std::array<SymbolRequirement, 1> reqs = {
        SymbolRequirement{delayedDllName, "DelayedSampleFunction", false, {}, false},
    };

    resolver.ResolveAsync("test.delayed_load", reqs,
                          [&donePromise](std::span<const ResolvedSymbol> resolved) {
                              CallbackCapture cap;
                              cap.callbackThreadId = ::GetCurrentThreadId();
                              for (const auto& item : resolved)
                              {
                                  cap.symbols.push_back({std::string(item.symbol), item.address, item.source});
                              }
                              donePromise.set_value(std::move(cap));
                          });

    // 模块尚未加载前回调不应提前完成
    EXPECT_EQ(doneFuture.wait_for(std::chrono::milliseconds(80)), std::future_status::timeout);

    // 2. 动态加载目标测试 DLL，验证 LdrRegisterDllNotification 监听唤醒并完成后续解析与引擎线程回调
    wil::unique_hmodule loadedDll(::LoadLibraryW(delayedDllPath.c_str()));
    ASSERT_NE(loadedDll.get(), nullptr);
    const void* expectedFuncAddr = RequireExport(loadedDll.get(), "GpGetRealFunctionAddress")();

    ASSERT_EQ(doneFuture.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    const CallbackCapture capture = doneFuture.get();
    EXPECT_EQ(capture.callbackThreadId, m_engineThreadId);
    ASSERT_EQ(capture.symbols.size(), 1U);
    EXPECT_EQ(capture.symbols[0].symbol, "DelayedSampleFunction");
    EXPECT_EQ(capture.symbols[0].address, expectedFuncAddr);
    EXPECT_EQ(capture.symbols[0].source, ResolvedSymbol::Source::HostResolved);
}

TEST_F(SymbolResolverTest, HostOfflineWithoutFallbackFailsFastAndRecordsSharedStateReason)
{
    wil::unique_hmodule dll(::LoadLibraryW(m_fixtureDllPath.c_str()));
    ASSERT_NE(dll.get(), nullptr);

    // 共享状态中 hostPid 为 0 表示宿主未运行；将超时设为 5000ms 以验证不会进入超时等待而是立即返回 NotFound
    auto sharedState = CreateSharedState(0U);
    SymbolResolver resolver(m_engineThread, MakeOptions(5000U));

    std::promise<CallbackCapture> donePromise;
    auto doneFuture = donePromise.get_future();
    const auto startTime = std::chrono::steady_clock::now();

    const std::array<SymbolRequirement, 1> reqs = {
        SymbolRequirement{L"gp_symbol_target.dll", "OfflineRequiredSymbol", false, {}, false},
    };

    resolver.ResolveAsync("test.host_offline", reqs,
                          [&donePromise](std::span<const ResolvedSymbol> resolved) {
                              CallbackCapture cap;
                              cap.callbackThreadId = ::GetCurrentThreadId();
                              for (const auto& item : resolved)
                              {
                                  cap.symbols.push_back({std::string(item.symbol), item.address, item.source});
                              }
                              donePromise.set_value(std::move(cap));
                          });

    ASSERT_EQ(doneFuture.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
    EXPECT_LT(elapsedMs, 1500);

    const CallbackCapture capture = doneFuture.get();
    EXPECT_EQ(capture.callbackThreadId, m_engineThreadId);
    ASSERT_EQ(capture.symbols.size(), 1U);
    EXPECT_EQ(capture.symbols[0].address, nullptr);
    EXPECT_EQ(capture.symbols[0].source, ResolvedSymbol::Source::NotFound);

    const auto& engineSec = sharedState.Get()->engine;
    const uint64_t seq = std::atomic_ref<uint64_t>(engineSec.statusSeq).load(std::memory_order_acquire);
    EXPECT_GT(seq, 0ULL);
    EXPECT_FALSE(ipc::IsSeqWriteInProgress(seq));
    EXPECT_TRUE(FAILED(engineSec.lastError));
    EXPECT_EQ(std::string_view(engineSec.lastErrorSource), "symbols:host_offline");
}

TEST_F(SymbolResolverTest, MultipleRequestersForSameModuleCoalesceIntoSingleHostBatch)
{
    wil::unique_hmodule dll(::LoadLibraryW(m_fixtureDllPath.c_str()));
    ASSERT_NE(dll.get(), nullptr);

    const void* funcAddr = RequireExport(dll.get(), "GpGetRealFunctionAddress")();
    const void* patternAddr = RequireExport(dll.get(), "GpGetPatternTargetAddress")();
    const uint32_t funcRva = ComputeRva(dll.get(), funcAddr);
    const uint32_t patternRva = ComputeRva(dll.get(), patternAddr);

    auto sharedState = CreateSharedState(::GetCurrentProcessId());

    FakeSymbolHost fakeHost(
        m_tempDir, m_objectPrefix,
        [funcRva, patternRva](const pe::SymbolRequest& req) -> std::optional<uint32_t> {
            if (req.symbolName == "SharedSymAlpha")
            {
                return funcRva;
            }
            if (req.symbolName == "SharedSymBeta")
            {
                return patternRva;
            }
            return std::nullopt;
        });

    SymbolResolver resolver(m_engineThread, MakeOptions());

    std::promise<CallbackCapture> alphaPromise;
    std::promise<CallbackCapture> betaPromise;
    auto alphaFuture = alphaPromise.get_future();
    auto betaFuture = betaPromise.get_future();

    // 模拟多个功能在引擎线程同一启动轮次中同时请求同一模块（包含重叠符号 SharedSymAlpha）
    ASSERT_EQ(
        m_engineThread.Post([&]() {
            const std::array<SymbolRequirement, 2> alphaReqs = {
                SymbolRequirement{L"gp_symbol_target.dll", "SharedSymAlpha", false, {}, false},
                SymbolRequirement{L"gp_symbol_target.dll", "SharedSymBeta", false, {}, false},
            };
            const std::array<SymbolRequirement, 1> betaReqs = {
                SymbolRequirement{L"gp_symbol_target.dll", "SharedSymAlpha", false, {}, false},
            };

            resolver.ResolveAsync("feature.alpha", alphaReqs,
                                  [&alphaPromise](std::span<const ResolvedSymbol> resolved) {
                                      CallbackCapture cap;
                                      cap.callbackThreadId = ::GetCurrentThreadId();
                                      for (const auto& item : resolved)
                                      {
                                          cap.symbols.push_back({std::string(item.symbol), item.address, item.source});
                                      }
                                      alphaPromise.set_value(std::move(cap));
                                  });

            resolver.ResolveAsync("feature.beta", betaReqs,
                                  [&betaPromise](std::span<const ResolvedSymbol> resolved) {
                                      CallbackCapture cap;
                                      cap.callbackThreadId = ::GetCurrentThreadId();
                                      for (const auto& item : resolved)
                                      {
                                          cap.symbols.push_back({std::string(item.symbol), item.address, item.source});
                                      }
                                      betaPromise.set_value(std::move(cap));
                                  });
        }),
        S_OK);

    ASSERT_EQ(alphaFuture.wait_for(std::chrono::seconds(5)), std::future_status::ready);
    ASSERT_EQ(betaFuture.wait_for(std::chrono::seconds(5)), std::future_status::ready);

    const CallbackCapture alphaCap = alphaFuture.get();
    const CallbackCapture betaCap = betaFuture.get();

    EXPECT_EQ(alphaCap.callbackThreadId, m_engineThreadId);
    ASSERT_EQ(alphaCap.symbols.size(), 2U);
    EXPECT_EQ(alphaCap.symbols[0].address, funcAddr);
    EXPECT_EQ(alphaCap.symbols[0].source, ResolvedSymbol::Source::HostResolved);
    EXPECT_EQ(alphaCap.symbols[1].address, patternAddr);
    EXPECT_EQ(alphaCap.symbols[1].source, ResolvedSymbol::Source::HostResolved);

    EXPECT_EQ(betaCap.callbackThreadId, m_engineThreadId);
    ASSERT_EQ(betaCap.symbols.size(), 1U);
    EXPECT_EQ(betaCap.symbols[0].address, funcAddr);
    EXPECT_EQ(betaCap.symbols[0].source, ResolvedSymbol::Source::HostResolved);

    fakeHost.Stop();
    EXPECT_EQ(fakeHost.WakeCount(), 1U);
    EXPECT_EQ(fakeHost.ObservedRequests().size(), 2U);
}

} // namespace
