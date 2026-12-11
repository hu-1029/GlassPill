#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>

#include <cstdint>
#include <cstdio>

namespace gp::base::core
{

HRESULT HResultFromLastError() noexcept
{
    const DWORD lastError = ::GetLastError();
    if (lastError == ERROR_SUCCESS)
    {
        return E_FAIL;
    }
    return HRESULT_FROM_WIN32(lastError);
}

std::wstring FormatHResult(HRESULT hr) noexcept
{
    wchar_t hexBuf[16] = {};
    ::_snwprintf_s(hexBuf, _TRUNCATE, L"0x%08X", static_cast<uint32_t>(hr));

    LPWSTR rawMessage = nullptr;
    const auto freeGuard = MakeScopeExit([&]() noexcept {
        if (rawMessage != nullptr)
        {
            ::LocalFree(rawMessage);
        }
    });

    constexpr DWORD kFlags =
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD chars = ::FormatMessageW(kFlags, nullptr, static_cast<DWORD>(hr),
                                         MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                         reinterpret_cast<LPWSTR>(&rawMessage), 0, nullptr);

    std::wstring_view messageView;
    if (chars > 0 && rawMessage != nullptr)
    {
        messageView = std::wstring_view(rawMessage, static_cast<size_t>(chars));
        while (!messageView.empty())
        {
            const wchar_t ch = messageView.back();
            if (ch == L'\r' || ch == L'\n' || ch == L' ' || ch == L'\t')
            {
                messageView.remove_suffix(1);
            }
            else
            {
                break;
            }
        }
    }

    try
    {
        std::wstring result(hexBuf);
        if (!messageView.empty())
        {
            result.reserve(result.size() + messageView.size() + 3);
            result.append(L" (");
            result.append(messageView);
            result.push_back(L')');
        }
        return result;
    }
    catch (...)
    {
        return {};
    }
}

std::string_view HResultName(HRESULT hr) noexcept
{
    switch (hr)
    {
    case S_OK:
        return "S_OK";
    case S_FALSE:
        return "S_FALSE";
    case E_UNEXPECTED:
        return "E_UNEXPECTED";
    case E_NOTIMPL:
        return "E_NOTIMPL";
    case E_NOINTERFACE:
        return "E_NOINTERFACE";
    case E_POINTER:
        return "E_POINTER";
    case E_ABORT:
        return "E_ABORT";
    case E_FAIL:
        return "E_FAIL";
    case E_PENDING:
        return "E_PENDING";
    case E_BOUNDS:
        return "E_BOUNDS";
    case E_CHANGED_STATE:
        return "E_CHANGED_STATE";
    case E_ILLEGAL_METHOD_CALL:
        return "E_ILLEGAL_METHOD_CALL";
    case E_ACCESSDENIED:
        return "E_ACCESSDENIED";
    case E_HANDLE:
        return "E_HANDLE";
    case E_OUTOFMEMORY:
        return "E_OUTOFMEMORY";
    case E_INVALIDARG:
        return "E_INVALIDARG";
    case CO_E_NOTINITIALIZED:
        return "CO_E_NOTINITIALIZED";
    case CLASS_E_CLASSNOTAVAILABLE:
        return "CLASS_E_CLASSNOTAVAILABLE";
    case REGDB_E_CLASSNOTREG:
        return "REGDB_E_CLASSNOTREG";
    case RPC_E_CHANGED_MODE:
        return "RPC_E_CHANGED_MODE";
    case RPC_E_DISCONNECTED:
        return "RPC_E_DISCONNECTED";
    case HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND):
        return "ERROR_FILE_NOT_FOUND";
    case HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND):
        return "ERROR_PATH_NOT_FOUND";
    case HRESULT_FROM_WIN32(ERROR_INVALID_DATA):
        return "ERROR_INVALID_DATA";
    case HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED):
        return "ERROR_NOT_SUPPORTED";
    case HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER):
        return "ERROR_INSUFFICIENT_BUFFER";
    case HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS):
        return "ERROR_ALREADY_EXISTS";
    case HRESULT_FROM_WIN32(ERROR_NOT_FOUND):
        return "ERROR_NOT_FOUND";
    case HRESULT_FROM_WIN32(ERROR_CANCELLED):
        return "ERROR_CANCELLED";
    case HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH):
        return "ERROR_REVISION_MISMATCH";
    case HRESULT_FROM_WIN32(ERROR_TIMEOUT):
        return "ERROR_TIMEOUT";
    default:
        return {};
    }
}

} // namespace gp::base::core
