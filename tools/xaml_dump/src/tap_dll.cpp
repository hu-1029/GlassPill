#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/ipc/shared_memory.h>
#include <gp/base/log/log.h>
#include <gp/base/os/os_info.h>
#include <gp/base/os/paths.h>
#include <gp/contracts/ids/ids.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/safety/guarded_call.h>
#include <gp/engine/xaml/inspector.h>
#include <gp/engine/xaml/tap_factory.h>
#include <gp/engine/xaml/xaml_host.h>

#include "dump_format.h"
#include "protocol.h"

#include <wil/resource.h>
#include <wil/result.h>

#include <atomic>
#include <combaseapi.h>
#include <cstdint>
#include <format>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <shlobj.h>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
namespace core = gp::base::core;
namespace ids = gp::contracts::ids;
namespace ipc = gp::base::ipc;
namespace os = gp::base::os;
namespace runtime = gp::engine::runtime;
namespace safety = gp::engine::safety;
namespace xaml = gp::engine::xaml;
namespace xd = gp::tools::xaml_dump;

HINSTANCE g_module = nullptr;
std::mutex g_serviceMutex;
std::atomic<bool> g_initialized{false};

struct DumpService
{
    runtime::EngineThread engine;
    std::unique_ptr<xaml::XamlHost> host;
    ipc::NamedEvent requestEvent;
    ipc::NamedEvent doneEvent;
    ipc::NamedEvent aliveEvent;
    ipc::SharedSection<xd::DumpExchange> exchange;
};

// 故意以进程生命周期常驻（不随 DLL_PROCESS_DETACH 析构），避免 explorer 退出时在加载器锁下阻塞或终止。
DumpService* g_service = nullptr;

HRESULT EnsureParentDirectory(std::wstring_view filePath) noexcept
{
    const size_t slashPos = filePath.find_last_of(L"\\/");
    if (slashPos == std::wstring_view::npos)
    {
        return S_OK;
    }
    if (slashPos == 2U && filePath[1] == L':')
    {
        return S_OK;
    }
    const auto ensureRes = os::EnsureDirectory(filePath.substr(0, slashPos));
    return ensureRes.Error();
}

HRESULT WriteAllUtf8(const std::wstring& filePath, std::string_view content) noexcept
{
    RETURN_IF_FAILED(EnsureParentDirectory(filePath));

    wil::unique_hfile file(::CreateFileW(filePath.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file.is_valid())
    {
        return core::HResultFromLastError();
    }

    size_t offset = 0;
    while (offset < content.size())
    {
        const size_t remaining = content.size() - offset;
        const DWORD chunk = static_cast<DWORD>(remaining > 0x1000000U ? 0x1000000U : remaining);
        DWORD written = 0;
        if (::WriteFile(file.get(), content.data() + offset, chunk, &written, nullptr) == FALSE)
        {
            return core::HResultFromLastError();
        }
        if (written == 0)
        {
            return E_FAIL;
        }
        offset += written;
    }

    return S_OK;
}

gp::Result<std::wstring> ResolveDefaultOutputPath(const os::OsInfo& osInfo, const SYSTEMTIME& localTime) noexcept
try
{
    auto localAppData = os::GetKnownFolder(FOLDERID_LocalAppData);
    GP_RETURN_IF_FAILED_RESULT(localAppData);
    const std::wstring dumpDir = os::JoinPath(localAppData.Value(), ids::kAppDataFolder, ids::kDumpsFolder);
    auto ensured = os::EnsureDirectory(dumpDir);
    GP_RETURN_IF_FAILED_RESULT(ensured);
    const std::wstring fileName = xd::BuildDefaultDumpFileName(osInfo.build, osInfo.ubr, localTime);
    return gp::Ok(os::JoinPath(ensured.Value(), fileName));
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}

void RecordFailure(xd::DumpExchange* shared, uint32_t requestId, HRESULT hr, std::wstring_view message) noexcept
{
    if (!shared)
    {
        return;
    }
    shared->lastHresult = static_cast<int32_t>(hr);
    shared->totalElementCount = 0;
    shared->exportedElementCount = 0;
    (void)xd::CopyWideToFixedBuffer(L"", shared->actualOutPath);
    if (!xd::CopyWideToFixedBuffer(message, shared->errorMessage))
    {
        const size_t maxLen = std::size(shared->errorMessage) - 1U;
        (void)xd::CopyWideToFixedBuffer(message.substr(0, maxLen), shared->errorMessage);
    }
    shared->completedRequestId = requestId;
}

void HandleDumpRequest(DumpService& service) noexcept
{
    GP_SCOPE_EXIT
    {
        (void)service.doneEvent.Set();
    };

    auto* shared = service.exchange.Get();
    uint32_t requestId = 0;
    std::wstring filter;
    std::wstring requestedOutPath;
    if (shared)
    {
        requestId = shared->requestId;
        filter = xd::ReadWideFromFixedBuffer(shared->filter);
        requestedOutPath = xd::ReadWideFromFixedBuffer(shared->requestedOutPath);
    }

    std::wstring errorText;
    const HRESULT hr = safety::GuardedCall("xaml_dump.execute", [&]() -> HRESULT {
        // 首次注入时等待 AdviseVisualTreeChange 完整回放当前可视树并排空引擎线程镜像。
        const HRESULT readyHr = service.host->WaitUntilReady(15000U);
        if (FAILED(readyHr))
        {
            errorText = L"XAML visual tree subscription did not become ready in time.";
            return readyHr;
        }
        (void)service.engine.InvokeSync([] {}, 5000U);

        std::vector<xaml::ElementSnapshot> snapshots;
        const HRESULT inspectHr = xaml::InspectTree(service.host->Mirror(), snapshots, 5000U);
        if (FAILED(inspectHr))
        {
            errorText = L"Failed to inspect XAML visual tree on UI threads.";
            return inspectHr;
        }

        xd::DumpMetadata metadata;
        metadata.processId = ::GetCurrentProcessId();
        if (auto osRes = os::QueryOsInfo(); osRes.Ok())
        {
            metadata.osInfo = std::move(osRes).Value();
        }
        ::GetLocalTime(&metadata.localTime);
        metadata.filter = filter;

        const xd::DumpDocument document = xd::BuildDumpDocument(snapshots, metadata);

        std::wstring outputPath = requestedOutPath;
        if (outputPath.empty())
        {
            auto defaultPath = ResolveDefaultOutputPath(metadata.osInfo, metadata.localTime);
            if (defaultPath.Failed())
            {
                errorText = L"Failed to resolve default dump directory under %LOCALAPPDATA%\\GlassPill\\dumps.";
                return defaultPath.Error();
            }
            outputPath = std::move(defaultPath).Value();
        }

        const std::string payload = document.json.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
        const HRESULT writeHr = WriteAllUtf8(outputPath, payload);
        if (FAILED(writeHr))
        {
            errorText = L"Failed to write XAML dump JSON file.";
            return writeHr;
        }

        if (shared)
        {
            shared->totalElementCount = document.stats.totalElements;
            shared->exportedElementCount = document.stats.exportedElements;
            shared->lastHresult = S_OK;
            (void)xd::CopyWideToFixedBuffer(L"", shared->errorMessage);
            if (!xd::CopyWideToFixedBuffer(outputPath, shared->actualOutPath))
            {
                errorText = L"Output path exceeds shared exchange buffer limit.";
                return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
            }
            shared->completedRequestId = requestId;
        }

        GP_LOG_INFO("xaml_dump", "Exported {} / {} elements to {}", document.stats.exportedElements,
                    document.stats.totalElements, core::WideToUtf8(outputPath));
        return S_OK;
    });

    if (FAILED(hr))
    {
        if (errorText.empty())
        {
            errorText = std::format(L"Unexpected failure during XAML dump (0x{:08X}).", static_cast<DWORD>(hr));
        }
        GP_LOG_WARN("xaml_dump", "Dump failed (hr=0x{:08X}): {}", static_cast<DWORD>(hr), core::WideToUtf8(errorText));
        RecordFailure(shared, requestId, hr, errorText);
    }
}

void WorkerLoop(DumpService* service) noexcept
{
    while (true)
    {
        const ipc::WaitResult wait = service->requestEvent.Wait(INFINITE);
        if (wait == ipc::WaitResult::Signaled)
        {
            HandleDumpRequest(*service);
        }
        else
        {
            break;
        }
    }
}

HRESULT EnsureDumpServiceStarted() noexcept
{
    const std::lock_guard guard(g_serviceMutex);
    if (g_service)
    {
        return S_OK;
    }

    return safety::GuardedCall("xaml_dump.init", [&]() -> HRESULT {
        auto service = std::make_unique<DumpService>();
        RETURN_IF_FAILED(service->engine.Start());

        service->host = std::make_unique<xaml::XamlHost>(service->engine);
        RETURN_IF_FAILED(service->host->AttachExternal());

        auto reqEvent = ipc::NamedEvent::Create(xd::kRequestEventName, false, false);
        RETURN_IF_FAILED(reqEvent.Error());
        service->requestEvent = std::move(reqEvent).Value();

        auto doneEvent = ipc::NamedEvent::Create(xd::kDoneEventName, true, false);
        RETURN_IF_FAILED(doneEvent.Error());
        service->doneEvent = std::move(doneEvent).Value();

        auto exchange = ipc::SharedSection<xd::DumpExchange>::CreateOrOpen(xd::kSharedExchangeName, xd::kSharedMagic,
                                                                           xd::kSharedVersion);
        RETURN_IF_FAILED(exchange.Error());
        service->exchange = std::move(exchange).Value();
        if (auto* shared = service->exchange.Get())
        {
            shared->tapPid = ::GetCurrentProcessId();
        }

        auto aliveEvent = ipc::NamedEvent::Create(xd::MakeAliveEventName(::GetCurrentProcessId()), true, true);
        RETURN_IF_FAILED(aliveEvent.Error());
        service->aliveEvent = std::move(aliveEvent).Value();

        DumpService* rawService = service.release();
        try
        {
            std::thread([rawService]() noexcept { WorkerLoop(rawService); }).detach();
        }
        catch (...)
        {
            g_service = rawService;
            g_initialized.store(true);
            throw;
        }

        g_service = rawService;
        g_initialized.store(true);
        return S_OK;
    });
}
} // namespace

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        g_module = module;
        ::DisableThreadLibraryCalls(module);
    }
    return TRUE;
}

_Check_return_ STDAPI DllGetClassObject(_In_ REFCLSID rclsid, _In_ REFIID riid, _Outptr_ LPVOID* ppv)
{
    if (!ppv)
    {
        return E_POINTER;
    }
    *ppv = nullptr;

    if (!::IsEqualCLSID(rclsid, xd::CLSID_GlassXamlDumpTap))
    {
        return CLASS_E_CLASSNOTAVAILABLE;
    }

    RETURN_IF_FAILED(EnsureDumpServiceStarted());
    return xaml::CreateTapClassFactory(riid, ppv);
}

STDAPI DllCanUnloadNow()
{
    // XAML 诊断 TAP 注入 explorer 后无法安全卸载，保持驻留直至 explorer 重启。
    return g_initialized.load() ? S_FALSE : S_OK;
}
