#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/ipc/shared_memory.h>
#include <gp/base/os/module.h>
#include <gp/base/os/paths.h>

#include "cli_options.h"
#include "protocol.h"

#include <wil/resource.h>

#include <algorithm>
#include <cstdio>
#include <exception>
#include <format>
#include <string>
#include <string_view>
#include <xamlom.h>

namespace
{
namespace core = gp::base::core;
namespace ipc = gp::base::ipc;
namespace os = gp::base::os;
namespace xd = gp::tools::xaml_dump;

// 管道和文件直接写 UTF-8，控制台走宽字符接口，避免更改调用者的代码页。
void WriteStream(FILE* stream, std::string_view text)
{
    if (text.empty())
    {
        return;
    }
    const HANDLE handle = ::GetStdHandle(stream == stdout ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE);
    DWORD mode = 0;
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE || !::GetConsoleMode(handle, &mode))
    {
        (void)std::fwrite(text.data(), 1, text.size(), stream);
        (void)std::fflush(stream);
        return;
    }
    const std::wstring wide = core::Utf8ToWide(text);
    size_t offset = 0;
    while (offset < wide.size())
    {
        const auto chunk = static_cast<DWORD>(std::min<size_t>(16384U, wide.size() - offset));
        DWORD written = 0;
        if (!::WriteConsoleW(handle, wide.data() + offset, chunk, &written, nullptr) || written == 0U)
        {
            break;
        }
        offset += written;
    }
}

int PrintError(std::string_view message, HRESULT hr = S_OK)
{
    if (FAILED(hr))
    {
        const std::string detail = core::WideToUtf8(core::FormatHResult(hr));
        const std::string line = std::format("error: {} ({})\n", message, detail);
        WriteStream(stderr, line);
    }
    else
    {
        const std::string line = std::format("error: {}\n", message);
        WriteStream(stderr, line);
    }
    return 1;
}

gp::Result<std::wstring> ResolveAbsolutePath(std::wstring_view inputPath) noexcept
try
{
    const std::wstring input(inputPath);
    const DWORD required = ::GetFullPathNameW(input.c_str(), 0, nullptr, nullptr);
    if (required == 0)
    {
        return gp::Fail(core::HResultFromLastError());
    }
    std::wstring resolved(required, L'\0');
    const DWORD written = ::GetFullPathNameW(input.c_str(), required, resolved.data(), nullptr);
    if (written == 0 || written >= required)
    {
        return gp::Fail(core::HResultFromLastError());
    }
    resolved.resize(written);
    return gp::Ok(std::move(resolved));
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}

gp::Result<DWORD> FindShellTrayExplorerPid() noexcept
{
    const HWND trayWnd = ::FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!trayWnd)
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    DWORD pid = 0;
    (void)::GetWindowThreadProcessId(trayWnd, &pid);
    if (pid == 0)
    {
        return gp::Fail(core::HResultFromLastError());
    }
    return gp::Ok(pid);
}

gp::Result<std::wstring> LocateTapDllPath() noexcept
try
{
    auto dirRes = os::GetModuleDirectory(nullptr);
    GP_RETURN_IF_FAILED_RESULT(dirRes);
    std::wstring dllPath = os::JoinPath(dirRes.Value(), L"xaml_dump_tap.dll");
    const DWORD attrs = ::GetFileAttributesW(dllPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0)
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
    }
    return gp::Ok(std::move(dllPath));
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}

HRESULT InjectTapIntoExplorer(DWORD explorerPid, const std::wstring& tapDllPath) noexcept
{
    wil::unique_hmodule xamlModule(::LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
    if (!xamlModule)
    {
        return core::HResultFromLastError();
    }

    const auto initialize = reinterpret_cast<decltype(&::InitializeXamlDiagnosticsEx)>(
        ::GetProcAddress(xamlModule.get(), "InitializeXamlDiagnosticsEx"));
    if (!initialize)
    {
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }

    constexpr uint32_t kMaxAttempts = 3U;
    HRESULT lastHr = E_FAIL;
    for (uint32_t attempt = 1U; attempt <= kMaxAttempts; ++attempt)
    {
        const std::wstring connectionName =
            std::format(L"GlassPill.XamlDump.{}.{}.{}", explorerPid, ::GetTickCount64(), attempt);
        lastHr = initialize(connectionName.c_str(), explorerPid, L"", tapDllPath.c_str(), xd::CLSID_GlassXamlDumpTap,
                            nullptr);
        if (SUCCEEDED(lastHr))
        {
            return S_OK;
        }
        if (lastHr != HRESULT_FROM_WIN32(ERROR_NOT_FOUND) || attempt == kMaxAttempts)
        {
            break;
        }
        ::Sleep(500U);
    }
    return lastHr;
}

int RunDump(const xd::CliOptions& options)
{
    std::wstring absoluteOutPath;
    if (!options.outPath.empty())
    {
        auto resolved = ResolveAbsolutePath(options.outPath);
        if (resolved.Failed())
        {
            return PrintError("Failed to resolve --out path", resolved.Error());
        }
        absoluteOutPath = std::move(resolved).Value();
        if (absoluteOutPath.size() >= std::size(xd::DumpExchange{}.requestedOutPath))
        {
            return PrintError("--out path is too long for IPC exchange buffer.");
        }
    }
    if (options.filter.size() >= std::size(xd::DumpExchange{}.filter))
    {
        return PrintError("--filter keyword is too long for IPC exchange buffer.");
    }

    const auto pidRes = FindShellTrayExplorerPid();
    if (pidRes.Failed())
    {
        return PrintError("Shell_TrayWnd was not found (ensure Windows Explorer taskbar is running)", pidRes.Error());
    }
    const DWORD explorerPid = pidRes.Value();

    auto mutexRes = ipc::NamedMutex::Create(xd::kClientMutexName);
    if (mutexRes.Failed())
    {
        return PrintError("Failed to create client synchronization mutex", mutexRes.Error());
    }
    auto clientMutex = std::move(mutexRes).Value();
    const ipc::WaitResult lockRes = clientMutex.Lock(options.timeoutMs);
    if (lockRes != ipc::WaitResult::Signaled && lockRes != ipc::WaitResult::Abandoned)
    {
        return PrintError("Timed out waiting for another xaml_dump.exe instance to finish.");
    }
    GP_SCOPE_EXIT
    {
        (void)clientMutex.Unlock();
    };

    auto reqRes = ipc::NamedEvent::Create(xd::kRequestEventName, false, false);
    if (reqRes.Failed())
    {
        return PrintError("Failed to create or open request event", reqRes.Error());
    }
    auto requestEvent = std::move(reqRes).Value();

    auto doneRes = ipc::NamedEvent::Create(xd::kDoneEventName, true, false);
    if (doneRes.Failed())
    {
        return PrintError("Failed to create or open done event", doneRes.Error());
    }
    auto doneEvent = std::move(doneRes).Value();

    auto exchangeRes = ipc::SharedSection<xd::DumpExchange>::CreateOrOpen(xd::kSharedExchangeName, xd::kSharedMagic,
                                                                          xd::kSharedVersion);
    if (exchangeRes.Failed())
    {
        return PrintError("Failed to create or open shared exchange memory", exchangeRes.Error());
    }
    auto exchange = std::move(exchangeRes).Value();
    auto* shared = exchange.Get();
    if (!shared)
    {
        return PrintError("Shared exchange memory view is invalid.");
    }

    // 通过 explorer 进程持有的 Alive 事件判断本轮是否需要首次注入 TAP。
    const auto aliveRes = ipc::NamedEvent::Open(xd::MakeAliveEventName(explorerPid), SYNCHRONIZE);
    if (aliveRes.Failed())
    {
        auto dllPathRes = LocateTapDllPath();
        if (dllPathRes.Failed())
        {
            return PrintError("xaml_dump_tap.dll was not found next to xaml_dump.exe", dllPathRes.Error());
        }
        const HRESULT injectHr = InjectTapIntoExplorer(explorerPid, dllPathRes.Value());
        if (FAILED(injectHr))
        {
            if (injectHr == E_ACCESSDENIED || injectHr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED))
            {
                return PrintError(
                    "InitializeXamlDiagnosticsEx denied access; run xaml_dump.exe at the same integrity level as "
                    "explorer.exe (non-elevated)",
                    injectHr);
            }
            return PrintError("InitializeXamlDiagnosticsEx failed to inject xaml_dump_tap.dll", injectHr);
        }
    }

    const uint32_t nextId = shared->requestId + 1U;
    shared->requestId = nextId;
    shared->lastHresult = static_cast<int32_t>(E_PENDING);
    shared->totalElementCount = 0;
    shared->exportedElementCount = 0;
    (void)xd::CopyWideToFixedBuffer(options.filter, shared->filter);
    (void)xd::CopyWideToFixedBuffer(absoluteOutPath, shared->requestedOutPath);
    (void)xd::CopyWideToFixedBuffer(L"", shared->actualOutPath);
    (void)xd::CopyWideToFixedBuffer(L"", shared->errorMessage);

    const HRESULT resetHr = doneEvent.Reset();
    if (FAILED(resetHr))
    {
        return PrintError("Failed to reset done event", resetHr);
    }
    const HRESULT setHr = requestEvent.Set();
    if (FAILED(setHr))
    {
        return PrintError("Failed to signal export request event", setHr);
    }

    const ipc::WaitResult waitRes = doneEvent.Wait(options.timeoutMs);
    if (waitRes == ipc::WaitResult::Timeout)
    {
        return PrintError("Timed out waiting for xaml_dump_tap.dll to finish exporting.");
    }
    if (waitRes != ipc::WaitResult::Signaled)
    {
        return PrintError("Failed while waiting for done event.");
    }

    const HRESULT dumpHr = static_cast<HRESULT>(shared->lastHresult);
    if (shared->completedRequestId != nextId || FAILED(dumpHr))
    {
        const std::wstring errMsg = xd::ReadWideFromFixedBuffer(shared->errorMessage);
        if (!errMsg.empty())
        {
            return PrintError(core::WideToUtf8(errMsg), FAILED(dumpHr) ? dumpHr : E_FAIL);
        }
        return PrintError("XAML dump failed inside explorer.exe", FAILED(dumpHr) ? dumpHr : E_FAIL);
    }

    const std::wstring outputPath = xd::ReadWideFromFixedBuffer(shared->actualOutPath);
    if (outputPath.empty())
    {
        return PrintError("xaml_dump_tap.dll succeeded but did not report an output path.");
    }

    const std::string line = core::WideToUtf8(outputPath) + "\n";
    WriteStream(stdout, line);
    return 0;
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    try
    {
        const xd::CliParseResult parsed = xd::ParseCliOptions(argc, argv);
        if (parsed.status == xd::CliParseStatus::Help)
        {
            WriteStream(stdout, xd::GetUsageText());
            return 0;
        }
        if (parsed.status == xd::CliParseStatus::Error)
        {
            const std::string line = std::format("error: {}\n", parsed.errorMessage);
            WriteStream(stderr, line);
            WriteStream(stderr, xd::GetUsageText());
            return 2;
        }
        return RunDump(parsed.options);
    }
    catch (const std::exception& ex)
    {
        return PrintError(ex.what());
    }
    catch (...)
    {
        return PrintError("Unexpected failure.");
    }
}
