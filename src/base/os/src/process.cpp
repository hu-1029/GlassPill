#include <gp/base/core/error.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/module.h>
#include <gp/base/os/process.h>

#include <wil/resource.h>

#include <tlhelp32.h>

namespace gp::base::os
{

namespace
{

constexpr size_t kInitialPathCapacity = 512U;
constexpr size_t kMaxPathCapacity = 65536U;

} // namespace

gp::Result<std::wstring> GetProcessImagePath(DWORD pid) noexcept
{
    if (pid == 0)
    {
        return gp::Fail(E_INVALIDARG);
    }

    wil::unique_handle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process.is_valid())
    {
        return gp::Fail(gp::base::core::HResultFromLastError());
    }

    try
    {
        size_t capacity = kInitialPathCapacity;
        while (capacity <= kMaxPathCapacity)
        {
            std::wstring buffer(capacity, L'\0');
            DWORD size = static_cast<DWORD>(capacity);
            if (::QueryFullProcessImageNameW(process.get(), 0, buffer.data(), &size) != FALSE)
            {
                buffer.resize(static_cast<size_t>(size));
                return gp::Ok(std::move(buffer));
            }

            const DWORD err = ::GetLastError();
            if (err != ERROR_INSUFFICIENT_BUFFER)
            {
                return gp::Fail(err != ERROR_SUCCESS ? HRESULT_FROM_WIN32(err) : E_FAIL);
            }
            capacity *= 2U;
        }
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

std::vector<DWORD> FindProcessesByName(std::wstring_view exeName) noexcept
{
    if (exeName.empty())
    {
        return {};
    }

    const HANDLE rawSnapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (rawSnapshot == INVALID_HANDLE_VALUE)
    {
        return {};
    }
    const wil::unique_handle snapshot(rawSnapshot);

    try
    {
        std::vector<DWORD> pids;
        PROCESSENTRY32W entry = {};
        entry.dwSize = sizeof(entry);

        if (::Process32FirstW(snapshot.get(), &entry) == FALSE)
        {
            return {};
        }

        do
        {
            if (gp::base::core::EqualsIgnoreCase(entry.szExeFile, exeName))
            {
                pids.push_back(entry.th32ProcessID);
            }
            entry.dwSize = sizeof(entry);
        } while (::Process32NextW(snapshot.get(), &entry) != FALSE);

        return pids;
    }
    catch (...)
    {
        return {};
    }
}

gp::Result<bool> IsProcessElevated(HANDLE processHandle) noexcept
{
    if (processHandle == nullptr)
    {
        return gp::Fail(E_INVALIDARG);
    }

    wil::unique_handle token;
    if (::OpenProcessToken(processHandle, TOKEN_QUERY, token.put()) == FALSE)
    {
        return gp::Fail(gp::base::core::HResultFromLastError());
    }

    TOKEN_ELEVATION elevation = {};
    DWORD returnedBytes = 0;
    if (::GetTokenInformation(token.get(), TokenElevation, &elevation, sizeof(elevation), &returnedBytes) == FALSE)
    {
        return gp::Fail(gp::base::core::HResultFromLastError());
    }

    return gp::Ok(elevation.TokenIsElevated != 0);
}

DWORD GetWindowProcessId(HWND hwnd) noexcept
{
    if (hwnd == nullptr)
    {
        return 0;
    }
    DWORD pid = 0;
    ::GetWindowThreadProcessId(hwnd, &pid);
    return pid;
}

gp::Result<std::wstring> GetCurrentProcessName() noexcept
{
    auto pathRes = GetModulePath(nullptr);
    GP_RETURN_IF_FAILED_RESULT(pathRes);

    try
    {
        const std::wstring_view pathView = pathRes.Value();
        const size_t sep = pathView.find_last_of(L"\\/");
        const std::wstring_view fileName = (sep == std::wstring_view::npos) ? pathView : pathView.substr(sep + 1U);
        return gp::Ok(std::wstring(fileName));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

} // namespace gp::base::os
