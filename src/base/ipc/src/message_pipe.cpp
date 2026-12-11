#include <gp/base/core/error.h>
#include <gp/base/core/strings.h>
#include <gp/base/ipc/message_pipe.h>
#include <gp/base/ipc/security.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

namespace gp::base::ipc
{

namespace
{

constexpr std::wstring_view kLocalPipePrefix = L"\\\\.\\pipe\\";
constexpr size_t kInlineFrameBytes = 4096U;
constexpr DWORD kWaitNamedPipeSliceMs = 250U;

gp::Result<std::wstring> NormalizePipePath(std::wstring_view name) noexcept
{
    if (name.empty() || name.find(L'\0') != std::wstring_view::npos)
    {
        return gp::Fail(E_INVALIDARG);
    }

    try
    {
        if (gp::base::core::StartsWithIgnoreCase(name, kLocalPipePrefix))
        {
            if (name.size() <= kLocalPipePrefix.size())
            {
                return gp::Fail(E_INVALIDARG);
            }
            return gp::Ok(std::wstring(name));
        }

        std::wstring fullPath(kLocalPipePrefix);
        fullPath.append(name);
        return gp::Ok(std::move(fullPath));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

struct IoDeadline
{
    bool isInfinite = true;
    uint64_t deadlineTick = 0ULL;
};

IoDeadline MakeDeadline(DWORD timeoutMs) noexcept
{
    if (timeoutMs == INFINITE)
    {
        return IoDeadline{true, 0ULL};
    }
    return IoDeadline{false, ::GetTickCount64() + static_cast<uint64_t>(timeoutMs)};
}

DWORD RemainingTimeoutMs(const IoDeadline& deadline) noexcept
{
    if (deadline.isInfinite)
    {
        return INFINITE;
    }

    const uint64_t now = ::GetTickCount64();
    if (now >= deadline.deadlineTick)
    {
        return 0U;
    }

    const uint64_t remaining = deadline.deadlineTick - now;
    constexpr uint64_t kMaxFiniteMs = static_cast<uint64_t>(INFINITE - 1U);
    return remaining > kMaxFiniteMs ? static_cast<DWORD>(kMaxFiniteMs) : static_cast<DWORD>(remaining);
}

HRESULT EnsureManualResetEvent(wil::unique_handle& eventHandle) noexcept
{
    if (eventHandle.is_valid())
    {
        return S_OK;
    }

    HANDLE rawEvent = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (rawEvent == nullptr)
    {
        return gp::base::core::HResultFromLastError();
    }

    eventHandle.reset(rawEvent);
    return S_OK;
}

bool CancelAndDrainOverlapped(HANDLE pipe, OVERLAPPED& overlapped, DWORD& transferred) noexcept
{
    // 取消挂起的内核 IRP 后必须以 bWait = TRUE 排空完成状态，确保栈上的 OVERLAPPED 结构体绝不被内核延迟写入
    (void)::CancelIoEx(pipe, &overlapped);
    return ::GetOverlappedResult(pipe, &overlapped, &transferred, TRUE) != FALSE;
}

HRESULT WriteExactOverlapped(HANDLE pipe, HANDLE eventHandle, const std::byte* data, size_t totalBytes,
                             const IoDeadline& deadline, bool& streamDesynced) noexcept
{
    streamDesynced = false;
    size_t offset = 0U;

    while (offset < totalBytes)
    {
        if (::ResetEvent(eventHandle) == FALSE)
        {
            streamDesynced = (offset > 0U);
            return gp::base::core::HResultFromLastError();
        }

        OVERLAPPED overlapped = {};
        overlapped.hEvent = eventHandle;

        const DWORD chunkBytes = static_cast<DWORD>(totalBytes - offset);
        DWORD writtenBytes = 0U;
        const BOOL writeOk = ::WriteFile(pipe, data + offset, chunkBytes, &writtenBytes, &overlapped);
        if (writeOk == FALSE)
        {
            const DWORD err = ::GetLastError();
            if (err != ERROR_IO_PENDING)
            {
                streamDesynced = (offset > 0U);
                return HRESULT_FROM_WIN32(err);
            }

            const DWORD waitMs = RemainingTimeoutMs(deadline);
            const DWORD waitCode = ::WaitForSingleObject(eventHandle, waitMs);
            if (waitCode == WAIT_TIMEOUT)
            {
                if (!CancelAndDrainOverlapped(pipe, overlapped, writtenBytes))
                {
                    streamDesynced = true;
                    return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
                }
            }
            else if (waitCode == WAIT_OBJECT_0)
            {
                if (::GetOverlappedResult(pipe, &overlapped, &writtenBytes, FALSE) == FALSE)
                {
                    const HRESULT hr = gp::base::core::HResultFromLastError();
                    streamDesynced = (offset > 0U);
                    return hr;
                }
            }
            else
            {
                (void)CancelAndDrainOverlapped(pipe, overlapped, writtenBytes);
                streamDesynced = true;
                return E_FAIL;
            }
        }

        if (writtenBytes == 0U)
        {
            streamDesynced = (offset > 0U);
            return E_UNEXPECTED;
        }
        offset += static_cast<size_t>(writtenBytes);
    }

    return S_OK;
}

HRESULT ReadExactOverlapped(HANDLE pipe, HANDLE eventHandle, std::byte* buffer, size_t totalBytes,
                            const IoDeadline& deadline, bool alreadyMidFrame, bool& streamDesynced) noexcept
{
    streamDesynced = false;
    size_t offset = 0U;

    while (offset < totalBytes)
    {
        if (::ResetEvent(eventHandle) == FALSE)
        {
            streamDesynced = alreadyMidFrame || (offset > 0U);
            return gp::base::core::HResultFromLastError();
        }

        OVERLAPPED overlapped = {};
        overlapped.hEvent = eventHandle;

        const DWORD chunkBytes = static_cast<DWORD>(totalBytes - offset);
        DWORD readBytes = 0U;
        const BOOL readOk = ::ReadFile(pipe, buffer + offset, chunkBytes, &readBytes, &overlapped);
        if (readOk == FALSE)
        {
            const DWORD err = ::GetLastError();
            if (err != ERROR_IO_PENDING)
            {
                streamDesynced = alreadyMidFrame || (offset > 0U);
                return (err == ERROR_HANDLE_EOF) ? HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE) : HRESULT_FROM_WIN32(err);
            }

            const DWORD waitMs = RemainingTimeoutMs(deadline);
            const DWORD waitCode = ::WaitForSingleObject(eventHandle, waitMs);
            if (waitCode == WAIT_TIMEOUT)
            {
                if (!CancelAndDrainOverlapped(pipe, overlapped, readBytes))
                {
                    // 若尚未消费当前帧的任何字节且取消成功，字节流边界依然对齐，后续仍可继续 Receive
                    streamDesynced = alreadyMidFrame || (offset > 0U);
                    return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
                }
            }
            else if (waitCode == WAIT_OBJECT_0)
            {
                if (::GetOverlappedResult(pipe, &overlapped, &readBytes, FALSE) == FALSE)
                {
                    const DWORD ovErr = ::GetLastError();
                    streamDesynced = alreadyMidFrame || (offset > 0U);
                    if (ovErr == ERROR_HANDLE_EOF || ovErr == ERROR_SUCCESS)
                    {
                        return HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE);
                    }
                    return HRESULT_FROM_WIN32(ovErr);
                }
            }
            else
            {
                (void)CancelAndDrainOverlapped(pipe, overlapped, readBytes);
                streamDesynced = true;
                return E_FAIL;
            }
        }

        if (readBytes == 0U)
        {
            streamDesynced = alreadyMidFrame || (offset > 0U);
            return HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE);
        }
        offset += static_cast<size_t>(readBytes);
    }

    return S_OK;
}

} // namespace

PipeConnection::PipeConnection(wil::unique_handle pipe) noexcept
{
    if (pipe.get() == INVALID_HANDLE_VALUE)
    {
        (void)pipe.release();
    }
    m_pipe = std::move(pipe);
}

void PipeConnection::Close() noexcept
{
    m_pipe.reset();
    m_readEvent.reset();
    m_writeEvent.reset();
}

HRESULT PipeConnection::Send(std::span<const std::byte> data, DWORD timeoutMs) noexcept
{
    if (!m_pipe.is_valid())
    {
        return E_HANDLE;
    }

    if (data.size() > kMaxPipeMessageBytes)
    {
        return HRESULT_FROM_WIN32(ERROR_MESSAGE_EXCEEDS_MAX_SIZE);
    }

    const HRESULT eventHr = EnsureManualResetEvent(m_writeEvent);
    if (FAILED(eventHr))
    {
        return eventHr;
    }

    const uint32_t payloadLength = static_cast<uint32_t>(data.size());
    const size_t frameBytes = sizeof(payloadLength) + data.size();
    const IoDeadline deadline = MakeDeadline(timeoutMs);
    const HANDLE pipe = m_pipe.get();
    const HANDLE ev = m_writeEvent.get();

    bool desynced = false;
    HRESULT hr = S_OK;

    if (frameBytes <= kInlineFrameBytes)
    {
        std::array<std::byte, kInlineFrameBytes> stackFrame = {};
        std::memcpy(stackFrame.data(), &payloadLength, sizeof(payloadLength));
        if (!data.empty())
        {
            std::memcpy(stackFrame.data() + sizeof(payloadLength), data.data(), data.size());
        }
        hr = WriteExactOverlapped(pipe, ev, stackFrame.data(), frameBytes, deadline, desynced);
    }
    else
    {
        try
        {
            std::vector<std::byte> heapFrame(frameBytes);
            std::memcpy(heapFrame.data(), &payloadLength, sizeof(payloadLength));
            std::memcpy(heapFrame.data() + sizeof(payloadLength), data.data(), data.size());
            hr = WriteExactOverlapped(pipe, ev, heapFrame.data(), frameBytes, deadline, desynced);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    if (FAILED(hr) && desynced)
    {
        Close();
    }
    return hr;
}

gp::Result<std::vector<std::byte>> PipeConnection::Receive(DWORD timeoutMs) noexcept
{
    if (!m_pipe.is_valid())
    {
        return gp::Fail(E_HANDLE);
    }

    const HRESULT eventHr = EnsureManualResetEvent(m_readEvent);
    if (FAILED(eventHr))
    {
        return gp::Fail(eventHr);
    }

    const IoDeadline deadline = MakeDeadline(timeoutMs);
    const HANDLE pipe = m_pipe.get();
    const HANDLE ev = m_readEvent.get();

    uint32_t payloadLength = 0U;
    bool desynced = false;
    auto* headerPtr = reinterpret_cast<std::byte*>(&payloadLength);
    const HRESULT headerHr = ReadExactOverlapped(pipe, ev, headerPtr, sizeof(payloadLength), deadline, false, desynced);
    if (FAILED(headerHr))
    {
        if (desynced)
        {
            Close();
        }
        return gp::Fail(headerHr);
    }

    if (payloadLength > kMaxPipeMessageBytes)
    {
        Close();
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_MESSAGE_EXCEEDS_MAX_SIZE));
    }

    try
    {
        std::vector<std::byte> payload(static_cast<size_t>(payloadLength));
        if (payloadLength > 0U)
        {
            std::byte* bodyPtr = payload.data();
            const size_t bodyLen = payload.size();
            const HRESULT bodyHr = ReadExactOverlapped(pipe, ev, bodyPtr, bodyLen, deadline, true, desynced);
            if (FAILED(bodyHr))
            {
                if (desynced)
                {
                    Close();
                }
                return gp::Fail(bodyHr);
            }
        }
        return gp::Ok(std::move(payload));
    }
    catch (...)
    {
        Close();
        return gp::Fail(E_OUTOFMEMORY);
    }
}

PipeServer::~PipeServer() noexcept
{
    Close();
}

void PipeServer::Close() noexcept
{
    m_pendingPipe.reset();
    m_acceptEvent.reset();
    m_securityDescriptor.reset();
    m_fullPipeName.clear();
}

gp::Result<wil::unique_handle> PipeServer::CreatePipeInstance(bool firstInstance) noexcept
{
    DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
    if (firstInstance)
    {
        openMode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
    }

    constexpr DWORD kPipeMode = PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS;
    constexpr DWORD kBufBytes = static_cast<DWORD>(kMaxPipeMessageBytes + sizeof(uint32_t));
    constexpr DWORD kMaxInst = PIPE_UNLIMITED_INSTANCES;

    SECURITY_ATTRIBUTES sa = {};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = m_securityDescriptor.get();
    sa.bInheritHandle = FALSE;

    const wchar_t* pipeName = m_fullPipeName.c_str();
    HANDLE rawPipe = ::CreateNamedPipeW(pipeName, openMode, kPipeMode, kMaxInst, kBufBytes, kBufBytes, 0U, &sa);
    if (rawPipe == INVALID_HANDLE_VALUE || rawPipe == nullptr)
    {
        return gp::Fail(gp::base::core::HResultFromLastError());
    }

    return gp::Ok(wil::unique_handle(rawPipe));
}

HRESULT PipeServer::Listen(std::wstring_view name) noexcept
{
    Close();

    auto pathRes = NormalizePipePath(name);
    if (pathRes.Failed())
    {
        return pathRes.Error();
    }

    auto sdRes = CreateCurrentUserOnlyDescriptor();
    if (sdRes.Failed())
    {
        return sdRes.Error();
    }

    const HRESULT eventHr = EnsureManualResetEvent(m_acceptEvent);
    if (FAILED(eventHr))
    {
        return eventHr;
    }

    m_fullPipeName = std::move(pathRes).Value();
    m_securityDescriptor = std::move(sdRes).Value();

    auto firstPipeRes = CreatePipeInstance(true);
    if (firstPipeRes.Failed())
    {
        const HRESULT err = firstPipeRes.Error();
        Close();
        return err;
    }

    m_pendingPipe = std::move(firstPipeRes).Value();
    return S_OK;
}

gp::Result<PipeConnection> PipeServer::Accept(DWORD timeoutMs) noexcept
{
    if (!m_pendingPipe.is_valid())
    {
        return gp::Fail(E_HANDLE);
    }

    const HRESULT eventHr = EnsureManualResetEvent(m_acceptEvent);
    if (FAILED(eventHr))
    {
        return gp::Fail(eventHr);
    }

    if (::ResetEvent(m_acceptEvent.get()) == FALSE)
    {
        return gp::Fail(gp::base::core::HResultFromLastError());
    }

    OVERLAPPED overlapped = {};
    overlapped.hEvent = m_acceptEvent.get();

    const BOOL connectOk = ::ConnectNamedPipe(m_pendingPipe.get(), &overlapped);
    if (connectOk == FALSE)
    {
        const DWORD err = ::GetLastError();
        if (err == ERROR_PIPE_CONNECTED)
        {
            // 客户端已在 Listen 与 Accept 之间完成连接，视为立即就绪
        }
        else if (err == ERROR_IO_PENDING)
        {
            DWORD transferred = 0U;
            const DWORD waitCode = ::WaitForSingleObject(m_acceptEvent.get(), timeoutMs);
            if (waitCode == WAIT_TIMEOUT)
            {
                if (!CancelAndDrainOverlapped(m_pendingPipe.get(), overlapped, transferred))
                {
                    return gp::Fail(HRESULT_FROM_WIN32(WAIT_TIMEOUT));
                }
            }
            else if (waitCode == WAIT_OBJECT_0)
            {
                if (::GetOverlappedResult(m_pendingPipe.get(), &overlapped, &transferred, FALSE) == FALSE)
                {
                    return gp::Fail(gp::base::core::HResultFromLastError());
                }
            }
            else
            {
                (void)CancelAndDrainOverlapped(m_pendingPipe.get(), overlapped, transferred);
                return gp::Fail(E_FAIL);
            }
        }
        else
        {
            return gp::Fail(HRESULT_FROM_WIN32(err));
        }
    }

    wil::unique_handle connectedPipe = std::move(m_pendingPipe);

    // 在已连接句柄仍存活期间预先创建下一个监听实例，保持管道名安全描述符锁定并衔接后续客户端
    auto nextPipeRes = CreatePipeInstance(false);
    if (nextPipeRes.Ok())
    {
        m_pendingPipe = std::move(nextPipeRes).Value();
    }

    return gp::Ok(PipeConnection(std::move(connectedPipe)));
}

gp::Result<PipeConnection> PipeClient::Connect(std::wstring_view name, DWORD timeoutMs) noexcept
{
    auto pathRes = NormalizePipePath(name);
    GP_RETURN_IF_FAILED_RESULT(pathRes);

    const IoDeadline deadline = MakeDeadline(timeoutMs);
    const wchar_t* pipePath = pathRes.Value().c_str();
    constexpr DWORD kAccess = GENERIC_READ | GENERIC_WRITE;

    for (;;)
    {
        HANDLE rawPipe = ::CreateFileW(pipePath, kAccess, 0U, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (rawPipe != INVALID_HANDLE_VALUE && rawPipe != nullptr)
        {
            return gp::Ok(PipeConnection(wil::unique_handle(rawPipe)));
        }

        const DWORD err = ::GetLastError();
        if (err != ERROR_PIPE_BUSY)
        {
            return gp::Fail(err != ERROR_SUCCESS ? HRESULT_FROM_WIN32(err) : E_FAIL);
        }

        const DWORD remainingMs = RemainingTimeoutMs(deadline);
        if (remainingMs == 0U)
        {
            return gp::Fail(HRESULT_FROM_WIN32(WAIT_TIMEOUT));
        }

        const DWORD clampedMs = (std::min)(remainingMs, kWaitNamedPipeSliceMs);
        const DWORD sliceMs = deadline.isInfinite ? kWaitNamedPipeSliceMs : clampedMs;
        if (::WaitNamedPipeW(pipePath, sliceMs) == FALSE)
        {
            const DWORD waitErr = ::GetLastError();
            if (waitErr == ERROR_SEM_TIMEOUT)
            {
                if (!deadline.isInfinite && RemainingTimeoutMs(deadline) == 0U)
                {
                    return gp::Fail(HRESULT_FROM_WIN32(WAIT_TIMEOUT));
                }
                continue;
            }
            return gp::Fail(waitErr != ERROR_SUCCESS ? HRESULT_FROM_WIN32(waitErr) : E_FAIL);
        }
    }
}

} // namespace gp::base::ipc
