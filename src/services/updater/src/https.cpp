#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>

#include "internal.h"

#include <wil/resource.h>
#include <wil/result.h>

#include <algorithm>
#include <array>
#include <winhttp.h>

namespace gp::services::updater::detail
{
namespace
{
using HttpHandle = wil::unique_any<HINTERNET, decltype(&::WinHttpCloseHandle), ::WinHttpCloseHandle>;

bool Crack(std::wstring_view url, URL_COMPONENTS& parts) noexcept
{
    if (url.size() > 8192 || !base::core::StartsWithIgnoreCase(url, L"https://") ||
        std::any_of(url.begin(), url.end(), [](wchar_t ch) { return ch <= L' ' || ch == L'\\' || ch == L'#'; }))
        return false;

    const auto authority = url.substr(8, url.find_first_of(L"/?", 8) - 8);
    if (authority.empty() || authority.find(L'@') != std::wstring_view::npos)
        return false;

    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = MAXDWORD;
    return ::WinHttpCrackUrl(url.data(), static_cast<DWORD>(url.size()), 0, &parts) &&
           parts.nScheme == INTERNET_SCHEME_HTTPS && parts.dwHostNameLength && parts.nPort;
}

struct RequestState
{
    wil::unique_event_nothrow ready;
    wil::unique_event_nothrow closed;
    wil::unique_event_nothrow cancel;
    DWORD error = ERROR_SUCCESS;
    DWORD bytes = 0;

    HRESULT Wait(BOOL started) const noexcept
    {
        RETURN_LAST_ERROR_IF(!started);
        const HANDLE events[] = {cancel.get(), ready.get()};
        const auto result = ::WaitForMultipleObjects(2, events, FALSE, 30000);
        if (result == WAIT_OBJECT_0)
            return kCancelled;
        if (result == WAIT_TIMEOUT)
            return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        RETURN_LAST_ERROR_IF(result != WAIT_OBJECT_0 + 1);
        return HRESULT_FROM_WIN32(error);
    }
};

void CALLBACK OnStatus(HINTERNET, DWORD_PTR context, DWORD status, void* info, DWORD length) noexcept
{
    auto& state = *reinterpret_cast<RequestState*>(context);
    switch (status)
    {
    case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
        state.closed.SetEvent();
        return;
    case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
        state.error = static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError;
        break;
    case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
        state.bytes = length;
        break;
    case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
    case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        break;
    default:
        return;
    }
    state.ready.SetEvent();
}
} // namespace

bool IsHttps(std::wstring_view url) noexcept
{
    URL_COMPONENTS parts{};
    return Crack(url, parts);
}

HRESULT GetHttps(std::wstring_view url, const Sink& sink, std::stop_token token)
{
    if (token.stop_requested())
        return kCancelled;
    URL_COMPONENTS parts{};
    if (!Crack(url, parts))
        return E_INVALIDARG;
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path = parts.dwUrlPathLength ? std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength) : L"/";
    if (parts.dwExtraInfoLength)
        path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

    HttpHandle session(::WinHttpOpen(L"GlassPill/Updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
    RETURN_LAST_ERROR_IF(!session);
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    RETURN_IF_WIN32_BOOL_FALSE(
        ::WinHttpSetOption(session.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols)));
    RETURN_IF_WIN32_BOOL_FALSE(::WinHttpSetTimeouts(session.get(), 10000, 10000, 20000, 20000));
    HttpHandle connection(::WinHttpConnect(session.get(), host.c_str(), parts.nPort, 0));
    RETURN_LAST_ERROR_IF(!connection);
    HttpHandle request(::WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    RETURN_LAST_ERROR_IF(!request);
    // GitHub Releases 需要跨域跳转，但绝不允许明文降级或自动发送登录凭据。
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    DWORD disabled = WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_COOKIES;
    RETURN_IF_WIN32_BOOL_FALSE(
        ::WinHttpSetOption(request.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects)));
    RETURN_IF_WIN32_BOOL_FALSE(
        ::WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)));

    RequestState state;
    RETURN_IF_FAILED(state.ready.create(wil::EventOptions::None));
    RETURN_IF_FAILED(state.closed.create(wil::EventOptions::None));
    RETURN_IF_FAILED(state.cancel.create(wil::EventOptions::ManualReset));
    const std::stop_callback cancel(token, [&]() noexcept { state.cancel.SetEvent(); });
    auto context = reinterpret_cast<DWORD_PTR>(&state);
    RETURN_IF_WIN32_BOOL_FALSE(
        ::WinHttpSetOption(request.get(), WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)));
    constexpr DWORD kMask = WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE | WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE |
                            WINHTTP_CALLBACK_FLAG_READ_COMPLETE | WINHTTP_CALLBACK_FLAG_REQUEST_ERROR |
                            WINHTTP_CALLBACK_FLAG_HANDLES;
    RETURN_LAST_ERROR_IF(::WinHttpSetStatusCallback(request.get(), OnStatus, kMask, 0) ==
                         WINHTTP_INVALID_STATUS_CALLBACK);
    std::array<char, 64 * 1024> buffer;
    // 取消异步读取时，缓冲区和回调上下文必须存活到最后一次关闭通知。
    const auto close = base::core::MakeScopeExit([&]() noexcept {
        request.reset();
        state.closed.wait();
    });
    RETURN_IF_FAILED(state.Wait(::WinHttpSendRequest(request.get(), nullptr, 0, nullptr, 0, 0, context)));
    RETURN_IF_FAILED(state.Wait(::WinHttpReceiveResponse(request.get(), nullptr)));
    DWORD status = 0;
    DWORD size = sizeof(status);
    RETURN_IF_WIN32_BOOL_FALSE(::WinHttpQueryHeaders(
        request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr));
    if (status != HTTP_STATUS_OK)
        return status == HTTP_STATUS_NOT_FOUND ? HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)
                                               : HRESULT_FROM_WIN32(ERROR_WINHTTP_INVALID_SERVER_RESPONSE);

    while (!token.stop_requested())
    {
        RETURN_IF_FAILED(
            state.Wait(::WinHttpReadData(request.get(), buffer.data(), static_cast<DWORD>(buffer.size()), nullptr)));
        if (!state.bytes)
            return S_OK;
        RETURN_IF_FAILED(sink({buffer.data(), state.bytes}));
    }
    return kCancelled;
}
} // namespace gp::services::updater::detail
