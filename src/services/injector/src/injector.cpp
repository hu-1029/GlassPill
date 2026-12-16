#include <gp/base/core/error.h>
#include <gp/base/core/win32.h>
#include <gp/base/log/log.h>
#include <gp/base/os/file_version.h>
#include <gp/base/os/module.h>
#include <gp/base/os/process.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/services/injector/injector.h>

#include <wil/resource.h>
#include <wil/result.h>

#include <atomic>
#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <xamlom.h>

namespace gp::services::injector
{

namespace
{

uint64_t NextUniqueTimestamp() noexcept
{
    static std::atomic<uint64_t> lastTimestamp{0ULL};
    FILETIME fileTime = {};
    ::GetSystemTimeAsFileTime(&fileTime);
    const uint64_t current =
        (static_cast<uint64_t>(fileTime.dwHighDateTime) << 32U) | static_cast<uint64_t>(fileTime.dwLowDateTime);

    // 同一时钟刻度内发生连续重试或并发调用时强制单调递增，避免诊断连接名冲突。
    uint64_t observed = lastTimestamp.load(std::memory_order_relaxed);
    while (true)
    {
        const uint64_t next = (current > observed) ? current : (observed + 1ULL);
        if (lastTimestamp.compare_exchange_weak(observed, next, std::memory_order_relaxed))
        {
            return next;
        }
    }
}

constexpr bool IsXamlNotReadyError(HRESULT hr) noexcept
{
    switch (hr)
    {
    case HRESULT_FROM_WIN32(ERROR_NOT_FOUND):
    case HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND):
    case HRESULT_FROM_WIN32(ERROR_PIPE_BUSY):
    case HRESULT_FROM_WIN32(ERROR_NOT_READY):
    case HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE):
    case E_NOT_VALID_STATE:
    case E_PENDING:
        return true;
    default:
        return false;
    }
}

gp::Result<std::wstring> ResolveFullPath(std::wstring_view path) noexcept
{
    try
    {
        const std::wstring input(path);
        const DWORD required = ::GetFullPathNameW(input.c_str(), 0U, nullptr, nullptr);
        if (required == 0U)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }

        std::wstring full(static_cast<size_t>(required), L'\0');
        const DWORD written = ::GetFullPathNameW(input.c_str(), required, full.data(), nullptr);
        if (written == 0U || written >= required)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }

        full.resize(static_cast<size_t>(written));
        return gp::Ok(std::move(full));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

} // namespace

gp::Result<DWORD> FindShellExplorerPid() noexcept
{
    if (const HWND shellWindow = ::GetShellWindow(); shellWindow != nullptr)
    {
        if (const DWORD pid = gp::base::os::GetWindowProcessId(shellWindow); pid != 0U)
        {
            return gp::Ok(pid);
        }
    }

    if (const HWND trayWindow = ::FindWindowW(L"Shell_TrayWnd", nullptr); trayWindow != nullptr)
    {
        if (const DWORD pid = gp::base::os::GetWindowProcessId(trayWindow); pid != 0U)
        {
            return gp::Ok(pid);
        }
    }

    GP_LOG_DEBUG("injector", "shell explorer window not found");
    return gp::Fail(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
}

HRESULT InjectLoader(DWORD explorerPid, const InjectOptions& options) noexcept
try
{
    if (explorerPid == 0U || options.loaderPath.empty())
    {
        return E_INVALIDARG;
    }

    const DWORD attrs = ::GetFileAttributesW(options.loaderPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES)
    {
        const HRESULT hr = gp::base::core::HResultFromLastError();
        GP_LOG_ERROR("injector", "loader file not accessible: '{}' (0x{:08X})", options.loaderPath,
                     static_cast<DWORD>(hr));
        return hr;
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0U)
    {
        GP_LOG_ERROR("injector", "loader path points to a directory: '{}'", options.loaderPath);
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }

    // 目标 explorer 进程的工作目录与宿主不同，注入前统一展开为绝对路径。
    auto resolvedPathRes = ResolveFullPath(options.loaderPath);
    if (resolvedPathRes.Failed())
    {
        GP_LOG_ERROR("injector", "failed to resolve loader path: '{}' (0x{:08X})", options.loaderPath,
                     static_cast<DWORD>(resolvedPathRes.Error()));
        return resolvedPathRes.Error();
    }
    const std::wstring loaderFullPath = std::move(resolvedPathRes).Value();

    const auto hostPathRes = gp::base::os::GetModulePath(nullptr);
    if (hostPathRes.Failed())
    {
        GP_LOG_ERROR("injector", "failed to query host executable path: 0x{:08X}",
                     static_cast<DWORD>(hostPathRes.Error()));
        return hostPathRes.Error();
    }

    const auto hostVersionRes = gp::base::os::GetFileVersion(hostPathRes.Value());
    if (hostVersionRes.Failed())
    {
        GP_LOG_ERROR("injector", "failed to read host file version: '{}' (0x{:08X})", hostPathRes.Value(),
                     static_cast<DWORD>(hostVersionRes.Error()));
        return hostVersionRes.Error();
    }

    const auto loaderVersionRes = gp::base::os::GetFileVersion(loaderFullPath);
    if (loaderVersionRes.Failed())
    {
        GP_LOG_ERROR("injector", "failed to read loader file version: '{}' (0x{:08X})", loaderFullPath,
                     static_cast<DWORD>(loaderVersionRes.Error()));
        return loaderVersionRes.Error();
    }

    const gp::base::os::FileVersion& hostVersion = hostVersionRes.Value();
    const gp::base::os::FileVersion& loaderVersion = loaderVersionRes.Value();
    if (loaderVersion != hostVersion)
    {
        GP_LOG_ERROR("injector", "loader version mismatch: host={}.{}.{}.{}, loader={}.{}.{}.{} ('{}')",
                     hostVersion.major, hostVersion.minor, hostVersion.build, hostVersion.revision, loaderVersion.major,
                     loaderVersion.minor, loaderVersion.build, loaderVersion.revision, loaderFullPath);
        return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    }

    wil::unique_hmodule xamlModule(::LoadLibraryExW(L"Windows.UI.Xaml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
    if (!xamlModule)
    {
        const HRESULT hr = gp::base::core::HResultFromLastError();
        GP_LOG_ERROR("injector", "failed to load Windows.UI.Xaml.dll: 0x{:08X}", static_cast<DWORD>(hr));
        return hr;
    }

    const auto initialize = reinterpret_cast<decltype(&::InitializeXamlDiagnosticsEx)>(
        ::GetProcAddress(xamlModule.get(), "InitializeXamlDiagnosticsEx"));
    if (initialize == nullptr)
    {
        GP_LOG_ERROR("injector", "InitializeXamlDiagnosticsEx export not found in Windows.UI.Xaml.dll");
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }

    for (uint32_t retry = 0U;; ++retry)
    {
        const std::wstring connectionName = std::format(L"GlassPill.Inject.{}", NextUniqueTimestamp());
        const HRESULT hr = initialize(connectionName.c_str(), explorerPid, L"", loaderFullPath.c_str(),
                                      gp::contracts::ids::CLSID_GlassXamlTap, nullptr);
        if (SUCCEEDED(hr))
        {
            GP_LOG_INFO("injector", "injected loader into explorer pid={} on attempt {} ('{}')", explorerPid,
                        retry + 1U, loaderFullPath);
            return S_OK;
        }

        if (!IsXamlNotReadyError(hr) || retry >= options.retries)
        {
            GP_LOG_ERROR("injector", "inject loader failed for explorer pid={} after {} attempt(s): 0x{:08X}",
                         explorerPid, retry + 1U, static_cast<DWORD>(hr));
            return hr;
        }

        GP_LOG_WARN("injector", "explorer pid={} xaml not ready (0x{:08X}), retry {}/{} in {} ms", explorerPid,
                    static_cast<DWORD>(hr), retry + 1U, options.retries, options.retryDelayMs);
        if (options.retryDelayMs > 0U)
        {
            ::Sleep(options.retryDelayMs);
        }
    }
}
CATCH_RETURN()

bool IsEngineLoaded(const gp::contracts::ipc::SharedStateV1& state, DWORD explorerPid) noexcept
{
    if (explorerPid == 0U)
    {
        return false;
    }
    return state.engine.enginePid == static_cast<uint32_t>(explorerPid) &&
           state.engine.status != gp::contracts::ipc::EngineStatus::NotLoaded;
}

} // namespace gp::services::injector
