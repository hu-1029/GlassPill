#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/log/log.h>
#include <gp/base/os/paths.h>
#include <gp/services/symbol_resolver/pdb_downloader.h>

#include <wil/resource.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <format>
#include <limits>
#include <utility>
#include <vector>
#include <winhttp.h>

namespace gp::services::symbol_resolver
{
namespace
{

constexpr uint32_t kDefaultDownloadTimeoutMs = 60000U;
constexpr uint32_t kMaxDownloadTimeoutMs = 600000U;
constexpr size_t kReadChunkBytes = 64U * 1024U;
constexpr size_t kHeaderSampleBytes = 32U;

using UniqueWinHttpHandle = wil::unique_any<HINTERNET, decltype(&::WinHttpCloseHandle), ::WinHttpCloseHandle>;

struct ScopedIeProxyConfig
{
    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG value{};

    ~ScopedIeProxyConfig() noexcept
    {
        if (value.lpszAutoConfigUrl != nullptr)
        {
            ::GlobalFree(value.lpszAutoConfigUrl);
        }
        if (value.lpszProxy != nullptr)
        {
            ::GlobalFree(value.lpszProxy);
        }
        if (value.lpszProxyBypass != nullptr)
        {
            ::GlobalFree(value.lpszProxyBypass);
        }
    }
};

struct ScopedProxyInfo
{
    WINHTTP_PROXY_INFO value{};

    ~ScopedProxyInfo() noexcept
    {
        if (value.lpszProxy != nullptr)
        {
            ::GlobalFree(value.lpszProxy);
        }
        if (value.lpszProxyBypass != nullptr)
        {
            ::GlobalFree(value.lpszProxyBypass);
        }
    }
};

struct AsyncHttpContext
{
    wil::unique_handle opEvent;
    wil::unique_handle closedEvent;
    std::atomic<bool> opSucceeded{false};
    std::atomic<DWORD> opError{ERROR_SUCCESS};
    std::atomic<DWORD> bytesTransferred{0U};
};

HRESULT HResultFromWinHttpError(DWORD error) noexcept
{
    if (error == ERROR_SUCCESS)
    {
        return E_FAIL;
    }
    if (error == ERROR_WINHTTP_OPERATION_CANCELLED)
    {
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    const HRESULT hr = HRESULT_FROM_WIN32(error);
    return FAILED(hr) ? hr : E_FAIL;
}

bool HasEmbeddedNull(std::wstring_view text) noexcept
{
    return text.find(L'\0') != std::wstring_view::npos;
}

bool HasAsciiControlChars(std::wstring_view text) noexcept
{
    for (const wchar_t ch : text)
    {
        if (ch <= 0x1FU)
        {
            return true;
        }
    }
    return false;
}

bool IsValidPdbBaseFileName(std::wstring_view name) noexcept
{
    if (name.empty() || name == L"." || name == L"..")
    {
        return false;
    }
    for (const wchar_t ch : name)
    {
        if (ch <= 0x1FU || ch == L'<' || ch == L'>' || ch == L':' || ch == L'"' || ch == L'/' || ch == L'\\' ||
            ch == L'|' || ch == L'?' || ch == L'*')
        {
            return false;
        }
    }
    if (name.back() == L'.' || name.back() == L' ')
    {
        return false;
    }
    return true;
}

struct ParsedSymbolServerSegments
{
    std::wstring pdbName;
    std::wstring signature;
};

gp::Result<ParsedSymbolServerSegments> ParseSymbolServerSegments(const base::pe::ModuleIdentity& identity) noexcept
{
    const std::wstring relPath = identity.ToSymbolServerPath();
    if (relPath.empty())
    {
        return gp::Fail(E_INVALIDARG);
    }

    const auto parts = base::core::Split(relPath, L'/', false);
    if (parts.size() != 3U || parts[0] != parts[2] || parts[1].empty())
    {
        return gp::Fail(E_INVALIDARG);
    }
    if (!IsValidPdbBaseFileName(parts[0]))
    {
        return gp::Fail(E_INVALIDARG);
    }

    try
    {
        ParsedSymbolServerSegments out;
        out.pdbName.assign(parts[0]);
        out.signature.assign(parts[1]);
        return gp::Ok(std::move(out));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

std::wstring PercentEncodeUrlSegment(std::wstring_view segment)
{
    const std::string utf8 = base::core::WideToUtf8(segment);
    if (utf8.empty())
    {
        return {};
    }

    std::wstring encoded;
    encoded.reserve(utf8.size());
    for (const char rawCh : utf8)
    {
        const auto byteVal = static_cast<uint8_t>(rawCh);
        const bool isUnreserved = (byteVal >= 'A' && byteVal <= 'Z') || (byteVal >= 'a' && byteVal <= 'z') ||
                                  (byteVal >= '0' && byteVal <= '9') || byteVal == '-' || byteVal == '_' ||
                                  byteVal == '.' || byteVal == '~';
        if (isUnreserved)
        {
            encoded.push_back(static_cast<wchar_t>(byteVal));
        }
        else
        {
            encoded.append(std::format(L"%{:02X}", byteVal));
        }
    }
    return encoded;
}

bool IsLoopbackHost(std::wstring_view hostName) noexcept
{
    return base::core::EqualsIgnoreCase(hostName, L"127.0.0.1") ||
           base::core::EqualsIgnoreCase(hostName, L"localhost") || base::core::EqualsIgnoreCase(hostName, L"::1") ||
           base::core::EqualsIgnoreCase(hostName, L"[::1]");
}

bool IsExistingValidPdbFile(const std::wstring& path) noexcept
{
    wil::unique_hfile file(::CreateFileW(path.c_str(), GENERIC_READ,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                         FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file)
    {
        return false;
    }

    std::array<std::byte, kHeaderSampleBytes> header{};
    DWORD bytesRead = 0U;
    if (::ReadFile(file.get(), header.data(), static_cast<DWORD>(header.size()), &bytesRead, nullptr) == FALSE)
    {
        return false;
    }
    return IsValidPdbHeader(std::span<const std::byte>(header.data(), bytesRead));
}

void ApplyAutoProxy(HINTERNET session, HINTERNET request, const std::wstring& downloadUrl,
                    std::wstring_view hostName) noexcept
{
    if (IsLoopbackHost(hostName))
    {
        return;
    }

    ScopedIeProxyConfig ieConfig;
    if (::WinHttpGetIEProxyConfigForCurrentUser(&ieConfig.value) != FALSE)
    {
        if (ieConfig.value.fAutoDetect != FALSE || ieConfig.value.lpszAutoConfigUrl != nullptr)
        {
            WINHTTP_AUTOPROXY_OPTIONS autoOpts{};
            if (ieConfig.value.fAutoDetect != FALSE)
            {
                autoOpts.dwFlags |= WINHTTP_AUTOPROXY_AUTO_DETECT;
                autoOpts.dwAutoDetectFlags = WINHTTP_AUTO_DETECT_TYPE_DHCP | WINHTTP_AUTO_DETECT_TYPE_DNS_A;
            }
            if (ieConfig.value.lpszAutoConfigUrl != nullptr)
            {
                autoOpts.dwFlags |= WINHTTP_AUTOPROXY_CONFIG_URL;
                autoOpts.lpszAutoConfigUrl = ieConfig.value.lpszAutoConfigUrl;
            }
            autoOpts.fAutoLogonIfChallenged = TRUE;

            ScopedProxyInfo resolvedProxy;
            if (::WinHttpGetProxyForUrl(session, downloadUrl.c_str(), &autoOpts, &resolvedProxy.value) != FALSE)
            {
                (void)::WinHttpSetOption(request, WINHTTP_OPTION_PROXY, &resolvedProxy.value,
                                         sizeof(resolvedProxy.value));
                return;
            }
        }

        if (ieConfig.value.lpszProxy != nullptr)
        {
            WINHTTP_PROXY_INFO namedProxy{};
            namedProxy.dwAccessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
            namedProxy.lpszProxy = ieConfig.value.lpszProxy;
            namedProxy.lpszProxyBypass = ieConfig.value.lpszProxyBypass;
            (void)::WinHttpSetOption(request, WINHTTP_OPTION_PROXY, &namedProxy, sizeof(namedProxy));
            return;
        }
        return;
    }

    ScopedProxyInfo defaultProxy;
    if (::WinHttpGetDefaultProxyConfiguration(&defaultProxy.value) != FALSE &&
        defaultProxy.value.dwAccessType != WINHTTP_ACCESS_TYPE_NO_PROXY)
    {
        (void)::WinHttpSetOption(request, WINHTTP_OPTION_PROXY, &defaultProxy.value, sizeof(defaultProxy.value));
    }
}

void CALLBACK OnWinHttpStatusCallback(HINTERNET, DWORD_PTR contextValue, DWORD internetStatus, void* statusInfo,
                                      DWORD statusInfoLength) noexcept
{
    if (contextValue == 0U)
    {
        return;
    }
    auto* ctx = reinterpret_cast<AsyncHttpContext*>(contextValue);

    if (internetStatus == WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE ||
        internetStatus == WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE)
    {
        ctx->opError.store(ERROR_SUCCESS, std::memory_order_relaxed);
        ctx->opSucceeded.store(true, std::memory_order_release);
        ::SetEvent(ctx->opEvent.get());
    }
    else if (internetStatus == WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE)
    {
        const DWORD available = (statusInfo != nullptr) ? *static_cast<const DWORD*>(statusInfo) : 0U;
        ctx->bytesTransferred.store(available, std::memory_order_relaxed);
        ctx->opError.store(ERROR_SUCCESS, std::memory_order_relaxed);
        ctx->opSucceeded.store(true, std::memory_order_release);
        ::SetEvent(ctx->opEvent.get());
    }
    else if (internetStatus == WINHTTP_CALLBACK_STATUS_READ_COMPLETE)
    {
        ctx->bytesTransferred.store(statusInfoLength, std::memory_order_relaxed);
        ctx->opError.store(ERROR_SUCCESS, std::memory_order_relaxed);
        ctx->opSucceeded.store(true, std::memory_order_release);
        ::SetEvent(ctx->opEvent.get());
    }
    else if (internetStatus == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR)
    {
        DWORD err = ERROR_WINHTTP_INTERNAL_ERROR;
        if (statusInfo != nullptr)
        {
            err = static_cast<const WINHTTP_ASYNC_RESULT*>(statusInfo)->dwError;
        }
        ctx->opError.store(err, std::memory_order_relaxed);
        ctx->opSucceeded.store(false, std::memory_order_release);
        ::SetEvent(ctx->opEvent.get());
    }
    else if (internetStatus == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING)
    {
        ::SetEvent(ctx->closedEvent.get());
    }
}

HRESULT WaitAsyncStep(AsyncHttpContext& ctx, HANDLE cancelEvent, DWORD timeoutMs) noexcept
{
    const std::array<HANDLE, 2> handles = {cancelEvent, ctx.opEvent.get()};
    const DWORD waitRes = ::WaitForMultipleObjects(2U, handles.data(), FALSE, timeoutMs);
    if (waitRes == WAIT_OBJECT_0)
    {
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    if (waitRes == WAIT_TIMEOUT)
    {
        return HRESULT_FROM_WIN32(ERROR_WINHTTP_TIMEOUT);
    }
    if (waitRes != (WAIT_OBJECT_0 + 1U))
    {
        return base::core::HResultFromLastError();
    }
    if (!ctx.opSucceeded.load(std::memory_order_acquire))
    {
        return HResultFromWinHttpError(ctx.opError.load(std::memory_order_acquire));
    }
    return S_OK;
}

} // namespace

gp::Result<std::wstring> BuildPdbDownloadUrl(const base::pe::ModuleIdentity& identity,
                                             std::wstring_view symbolServer) noexcept
{
    if (HasEmbeddedNull(symbolServer))
    {
        return gp::Fail(E_INVALIDARG);
    }

    std::wstring_view serverTrimmed = base::core::Trim(symbolServer);
    while (!serverTrimmed.empty() && (serverTrimmed.back() == L'/' || serverTrimmed.back() == L'\\'))
    {
        serverTrimmed.remove_suffix(1U);
    }
    if (serverTrimmed.empty() || HasAsciiControlChars(serverTrimmed))
    {
        return gp::Fail(E_INVALIDARG);
    }

    const auto segRes = ParseSymbolServerSegments(identity);
    GP_RETURN_IF_FAILED_RESULT(segRes);

    try
    {
        const std::wstring encodedPdb = PercentEncodeUrlSegment(segRes.Value().pdbName);
        if (encodedPdb.empty())
        {
            return gp::Fail(E_INVALIDARG);
        }
        return gp::Ok(std::format(L"{}/{}/{}/{}", serverTrimmed, encodedPdb, segRes.Value().signature, encodedPdb));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

gp::Result<std::wstring> BuildLocalPdbPath(const base::pe::ModuleIdentity& identity,
                                           std::wstring_view localStore) noexcept
{
    if (HasEmbeddedNull(localStore))
    {
        return gp::Fail(E_INVALIDARG);
    }

    const std::wstring_view storeTrimmed = base::core::Trim(localStore);
    if (storeTrimmed.empty() || HasAsciiControlChars(storeTrimmed))
    {
        return gp::Fail(E_INVALIDARG);
    }

    const auto segRes = ParseSymbolServerSegments(identity);
    GP_RETURN_IF_FAILED_RESULT(segRes);

    try
    {
        std::wstring normalizedStore(storeTrimmed);
        std::replace(normalizedStore.begin(), normalizedStore.end(), L'/', L'\\');

        std::wstring fullPath = base::os::JoinPath(normalizedStore, segRes.Value().pdbName, segRes.Value().signature,
                                                   segRes.Value().pdbName);
        if (fullPath.empty())
        {
            return gp::Fail(E_OUTOFMEMORY);
        }
        return gp::Ok(std::move(fullPath));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

bool IsValidPdbHeader(std::span<const std::byte> headerBytes) noexcept
{
    if (headerBytes.size() < kPdbMsf7SignaturePrefix.size())
    {
        return false;
    }
    return std::memcmp(headerBytes.data(), kPdbMsf7SignaturePrefix.data(), kPdbMsf7SignaturePrefix.size()) == 0;
}

gp::Result<std::wstring> DownloadPdb(const base::pe::ModuleIdentity& identity, const DownloadOptions& options,
                                     std::stop_token stopToken) noexcept
{
    if (stopToken.stop_requested())
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_CANCELLED));
    }

    auto localPathRes = BuildLocalPdbPath(identity, options.localStore);
    GP_RETURN_IF_FAILED_RESULT(localPathRes);
    std::wstring localPath = std::move(localPathRes).Value();

    if (IsExistingValidPdbFile(localPath))
    {
        return gp::Ok(std::move(localPath));
    }

    auto urlRes = BuildPdbDownloadUrl(identity, options.symbolServer);
    GP_RETURN_IF_FAILED_RESULT(urlRes);
    const std::wstring& downloadUrl = urlRes.Value();
    if (downloadUrl.size() > static_cast<size_t>((std::numeric_limits<DWORD>::max)()))
    {
        return gp::Fail(E_INVALIDARG);
    }

    URL_COMPONENTS urlComp{};
    urlComp.dwStructSize = sizeof(urlComp);
    urlComp.dwSchemeLength = static_cast<DWORD>(-1);
    urlComp.dwHostNameLength = static_cast<DWORD>(-1);
    urlComp.dwUrlPathLength = static_cast<DWORD>(-1);
    urlComp.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (::WinHttpCrackUrl(downloadUrl.c_str(), static_cast<DWORD>(downloadUrl.size()), 0U, &urlComp) == FALSE)
    {
        return gp::Fail(HResultFromWinHttpError(::GetLastError()));
    }
    if ((urlComp.nScheme != INTERNET_SCHEME_HTTP && urlComp.nScheme != INTERNET_SCHEME_HTTPS) ||
        urlComp.dwHostNameLength == 0U)
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_WINHTTP_UNRECOGNIZED_SCHEME));
    }

    std::wstring hostName;
    std::wstring pathAndQuery;
    std::wstring parentDir;
    std::wstring partialPath;
    std::vector<std::byte> readBuffer;
    try
    {
        hostName.assign(urlComp.lpszHostName, urlComp.dwHostNameLength);
        if (urlComp.dwUrlPathLength > 0U)
        {
            pathAndQuery.assign(urlComp.lpszUrlPath, urlComp.dwUrlPathLength);
        }
        else
        {
            pathAndQuery = L"/";
        }
        if (urlComp.dwExtraInfoLength > 0U)
        {
            pathAndQuery.append(urlComp.lpszExtraInfo, urlComp.dwExtraInfoLength);
        }

        const size_t lastSlash = localPath.find_last_of(L'\\');
        if (lastSlash == std::wstring::npos || lastSlash == 0U)
        {
            return gp::Fail(E_INVALIDARG);
        }
        parentDir = localPath.substr(0U, lastSlash);

        static std::atomic<uint32_t> s_partialCounter{0U};
        const uint32_t seq = s_partialCounter.fetch_add(1U, std::memory_order_relaxed);
        const DWORD pid = ::GetCurrentProcessId();
        const DWORD tid = ::GetCurrentThreadId();
        partialPath = std::format(L"{}.{}_{}_{}.partial", localPath, pid, tid, seq);
        readBuffer.resize(kReadChunkBytes);
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }

    const auto dirRes = base::os::EnsureDirectory(parentDir);
    GP_RETURN_IF_FAILED_RESULT(dirRes);

    bool partialRenamed = false;
    const auto partialCleanup = base::core::MakeScopeExit([&]() noexcept {
        if (!partialRenamed && !partialPath.empty())
        {
            (void)::DeleteFileW(partialPath.c_str());
        }
    });

    AsyncHttpContext ctx{};
    ctx.opEvent.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    ctx.closedEvent.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    const BOOL initialCanceled = stopToken.stop_requested() ? TRUE : FALSE;
    wil::unique_handle cancelEvent(::CreateEventW(nullptr, TRUE, initialCanceled, nullptr));
    if (!ctx.opEvent || !ctx.closedEvent || !cancelEvent)
    {
        return gp::Fail(base::core::HResultFromLastError());
    }

    const std::stop_callback stopCallback(stopToken, [&cancelEvent]() noexcept { ::SetEvent(cancelEvent.get()); });

    const uint32_t clampedTimeoutMs = std::min<uint32_t>(options.timeoutMs, kMaxDownloadTimeoutMs);
    const uint32_t effectiveTimeoutMs = (options.timeoutMs == 0U) ? kDefaultDownloadTimeoutMs : clampedTimeoutMs;
    const int timeoutInt = static_cast<int>(effectiveTimeoutMs);

    UniqueWinHttpHandle session(::WinHttpOpen(kSymbolServerUserAgent, WINHTTP_ACCESS_TYPE_NO_PROXY,
                                              WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
    if (!session)
    {
        return gp::Fail(HResultFromWinHttpError(::GetLastError()));
    }
    (void)::WinHttpSetTimeouts(session.get(), timeoutInt, timeoutInt, timeoutInt, timeoutInt);

    UniqueWinHttpHandle connect(::WinHttpConnect(session.get(), hostName.c_str(), urlComp.nPort, 0U));
    if (!connect)
    {
        return gp::Fail(HResultFromWinHttpError(::GetLastError()));
    }

    const DWORD requestFlags = (urlComp.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0U;
    HINTERNET rawRequest = ::WinHttpOpenRequest(connect.get(), L"GET", pathAndQuery.c_str(), nullptr,
                                                WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, requestFlags);
    if (rawRequest == nullptr)
    {
        return gp::Fail(HResultFromWinHttpError(::GetLastError()));
    }

    bool callbackArmed = false;
    const auto requestGuard = base::core::MakeScopeExit([&]() noexcept {
        if (rawRequest != nullptr)
        {
            ::WinHttpCloseHandle(rawRequest);
            rawRequest = nullptr;
            if (callbackArmed)
            {
                (void)::WaitForSingleObject(ctx.closedEvent.get(), INFINITE);
            }
        }
    });

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    (void)::WinHttpSetOption(rawRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    ApplyAutoProxy(session.get(), rawRequest, downloadUrl, hostName);
    if (stopToken.stop_requested())
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_CANCELLED));
    }

    auto contextPtr = reinterpret_cast<DWORD_PTR>(&ctx);
    if (::WinHttpSetOption(rawRequest, WINHTTP_OPTION_CONTEXT_VALUE, &contextPtr, sizeof(contextPtr)) == FALSE)
    {
        return gp::Fail(HResultFromWinHttpError(::GetLastError()));
    }

    constexpr DWORD kCallbackMask = WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE |
                                    WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE | WINHTTP_CALLBACK_FLAG_DATA_AVAILABLE |
                                    WINHTTP_CALLBACK_FLAG_READ_COMPLETE | WINHTTP_CALLBACK_FLAG_REQUEST_ERROR |
                                    WINHTTP_CALLBACK_FLAG_HANDLE_CLOSING;
    if (::WinHttpSetStatusCallback(rawRequest, &OnWinHttpStatusCallback, kCallbackMask, 0U) ==
        WINHTTP_INVALID_STATUS_CALLBACK)
    {
        return gp::Fail(HResultFromWinHttpError(::GetLastError()));
    }
    callbackArmed = true;

    ::ResetEvent(ctx.opEvent.get());
    if (::WinHttpSendRequest(rawRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0U, WINHTTP_NO_REQUEST_DATA, 0U, 0U,
                             contextPtr) == FALSE)
    {
        return gp::Fail(HResultFromWinHttpError(::GetLastError()));
    }
    HRESULT stepHr = WaitAsyncStep(ctx, cancelEvent.get(), effectiveTimeoutMs);
    if (FAILED(stepHr))
    {
        return gp::Fail(stepHr);
    }

    ::ResetEvent(ctx.opEvent.get());
    if (::WinHttpReceiveResponse(rawRequest, nullptr) == FALSE)
    {
        return gp::Fail(HResultFromWinHttpError(::GetLastError()));
    }
    stepHr = WaitAsyncStep(ctx, cancelEvent.get(), effectiveTimeoutMs);
    if (FAILED(stepHr))
    {
        return gp::Fail(stepHr);
    }

    DWORD statusCode = 0U;
    DWORD statusCodeSize = sizeof(statusCode);
    if (::WinHttpQueryHeaders(rawRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                              WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusCodeSize,
                              WINHTTP_NO_HEADER_INDEX) == FALSE)
    {
        return gp::Fail(HResultFromWinHttpError(::GetLastError()));
    }
    if (statusCode == HTTP_STATUS_NOT_FOUND)
    {
        GP_LOG_WARN("symbol_resolver", "PDB not found on server (404): '{}'", downloadUrl);
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
    }
    if (statusCode != HTTP_STATUS_OK)
    {
        GP_LOG_WARN("symbol_resolver", "PDB download unexpected HTTP status {} from '{}'", statusCode, downloadUrl);
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_WINHTTP_INVALID_SERVER_RESPONSE));
    }

    wil::unique_hfile partialFile(::CreateFileW(partialPath.c_str(), GENERIC_WRITE, 0U, nullptr, CREATE_ALWAYS,
                                                FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!partialFile)
    {
        return gp::Fail(base::core::HResultFromLastError());
    }

    std::array<std::byte, kHeaderSampleBytes> headerSample{};
    size_t headerSampleSize = 0U;

    for (;;)
    {
        if (stopToken.stop_requested())
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_CANCELLED));
        }

        ::ResetEvent(ctx.opEvent.get());
        if (::WinHttpQueryDataAvailable(rawRequest, nullptr) == FALSE)
        {
            return gp::Fail(HResultFromWinHttpError(::GetLastError()));
        }
        stepHr = WaitAsyncStep(ctx, cancelEvent.get(), effectiveTimeoutMs);
        if (FAILED(stepHr))
        {
            return gp::Fail(stepHr);
        }

        const DWORD available = ctx.bytesTransferred.load(std::memory_order_acquire);
        if (available == 0U)
        {
            break;
        }

        const DWORD toRead = std::min<DWORD>(available, static_cast<DWORD>(readBuffer.size()));
        ::ResetEvent(ctx.opEvent.get());
        if (::WinHttpReadData(rawRequest, readBuffer.data(), toRead, nullptr) == FALSE)
        {
            return gp::Fail(HResultFromWinHttpError(::GetLastError()));
        }
        stepHr = WaitAsyncStep(ctx, cancelEvent.get(), effectiveTimeoutMs);
        if (FAILED(stepHr))
        {
            return gp::Fail(stepHr);
        }

        const DWORD bytesRead = ctx.bytesTransferred.load(std::memory_order_acquire);
        if (bytesRead == 0U)
        {
            break;
        }

        if (headerSampleSize < headerSample.size())
        {
            const size_t copyCount = std::min<size_t>(headerSample.size() - headerSampleSize, bytesRead);
            std::memcpy(headerSample.data() + headerSampleSize, readBuffer.data(), copyCount);
            headerSampleSize += copyCount;
        }

        DWORD written = 0U;
        if (::WriteFile(partialFile.get(), readBuffer.data(), bytesRead, &written, nullptr) == FALSE ||
            written != bytesRead)
        {
            return gp::Fail(base::core::HResultFromLastError());
        }
    }

    (void)::FlushFileBuffers(partialFile.get());
    partialFile.reset();

    if (!IsValidPdbHeader(std::span<const std::byte>(headerSample.data(), headerSampleSize)))
    {
        GP_LOG_WARN("symbol_resolver", "downloaded file failed MSF 7.00 header validation: '{}'", downloadUrl);
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    }

    const DWORD moveFlags = MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH;
    if (::MoveFileExW(partialPath.c_str(), localPath.c_str(), moveFlags) == FALSE)
    {
        const HRESULT moveHr = base::core::HResultFromLastError();
        if (IsExistingValidPdbFile(localPath))
        {
            return gp::Ok(std::move(localPath));
        }
        return gp::Fail(moveHr);
    }

    partialRenamed = true;
    GP_LOG_INFO("symbol_resolver", "downloaded PDB ok: '{}'", localPath);
    return gp::Ok(std::move(localPath));
}

} // namespace gp::services::symbol_resolver
