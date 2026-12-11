#include <gp/base/core/error.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/ipc/security.h>

#include <limits>
#include <string>

namespace gp::base::ipc
{

namespace
{

gp::Result<std::wstring> ValidateAndCopyObjectName(std::wstring_view name) noexcept
{
    if (name.empty() || name.find(L'\0') != std::wstring_view::npos)
    {
        return gp::Fail(E_INVALIDARG);
    }

    try
    {
        return gp::Ok(std::wstring(name));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

WaitResult TranslateSingleWaitCode(DWORD code) noexcept
{
    switch (code)
    {
    case WAIT_OBJECT_0:
        return WaitResult::Signaled;
    case WAIT_TIMEOUT:
        return WaitResult::Timeout;
    case WAIT_ABANDONED:
        return WaitResult::Abandoned;
    default:
        return WaitResult::Failed;
    }
}

} // namespace

gp::Result<NamedEvent> NamedEvent::Create(std::wstring_view name, bool manualReset, bool initialState) noexcept
{
    auto nameRes = ValidateAndCopyObjectName(name);
    GP_RETURN_IF_FAILED_RESULT(nameRes);

    auto sdRes = CreateCurrentUserOnlyDescriptor();
    GP_RETURN_IF_FAILED_RESULT(sdRes);

    SECURITY_ATTRIBUTES securityAttrs = {};
    securityAttrs.nLength = sizeof(securityAttrs);
    securityAttrs.lpSecurityDescriptor = sdRes.Value().get();
    securityAttrs.bInheritHandle = FALSE;

    const BOOL manual = manualReset ? TRUE : FALSE;
    const BOOL initial = initialState ? TRUE : FALSE;

    ::SetLastError(ERROR_SUCCESS);
    HANDLE rawEvent = ::CreateEventW(&securityAttrs, manual, initial, nameRes.Value().c_str());
    const DWORD createErr = ::GetLastError();
    if (rawEvent == nullptr)
    {
        return gp::Fail(createErr != ERROR_SUCCESS ? HRESULT_FROM_WIN32(createErr) : E_FAIL);
    }

    return gp::Ok(NamedEvent(wil::unique_handle(rawEvent), createErr == ERROR_ALREADY_EXISTS));
}

gp::Result<NamedEvent> NamedEvent::Open(std::wstring_view name, DWORD desiredAccess) noexcept
{
    auto nameRes = ValidateAndCopyObjectName(name);
    GP_RETURN_IF_FAILED_RESULT(nameRes);

    HANDLE rawEvent = ::OpenEventW(desiredAccess, FALSE, nameRes.Value().c_str());
    if (rawEvent == nullptr)
    {
        return gp::Fail(gp::base::core::HResultFromLastError());
    }

    return gp::Ok(NamedEvent(wil::unique_handle(rawEvent), true));
}

HRESULT NamedEvent::Set() const noexcept
{
    if (!m_handle.is_valid())
    {
        return E_HANDLE;
    }
    if (::SetEvent(m_handle.get()) == FALSE)
    {
        return gp::base::core::HResultFromLastError();
    }
    return S_OK;
}

HRESULT NamedEvent::Reset() const noexcept
{
    if (!m_handle.is_valid())
    {
        return E_HANDLE;
    }
    if (::ResetEvent(m_handle.get()) == FALSE)
    {
        return gp::base::core::HResultFromLastError();
    }
    return S_OK;
}

WaitResult NamedEvent::Wait(DWORD timeoutMs) const noexcept
{
    if (!m_handle.is_valid())
    {
        return WaitResult::Failed;
    }
    return TranslateSingleWaitCode(::WaitForSingleObject(m_handle.get(), timeoutMs));
}

gp::Result<NamedMutex> NamedMutex::Create(std::wstring_view name, bool* alreadyExisted) noexcept
{
    if (alreadyExisted != nullptr)
    {
        *alreadyExisted = false;
    }

    auto nameRes = ValidateAndCopyObjectName(name);
    GP_RETURN_IF_FAILED_RESULT(nameRes);

    auto sdRes = CreateCurrentUserOnlyDescriptor();
    GP_RETURN_IF_FAILED_RESULT(sdRes);

    SECURITY_ATTRIBUTES securityAttrs = {};
    securityAttrs.nLength = sizeof(securityAttrs);
    securityAttrs.lpSecurityDescriptor = sdRes.Value().get();
    securityAttrs.bInheritHandle = FALSE;

    ::SetLastError(ERROR_SUCCESS);
    HANDLE rawMutex = ::CreateMutexW(&securityAttrs, FALSE, nameRes.Value().c_str());
    const DWORD createErr = ::GetLastError();
    if (rawMutex == nullptr)
    {
        return gp::Fail(createErr != ERROR_SUCCESS ? HRESULT_FROM_WIN32(createErr) : E_FAIL);
    }

    const bool existed = (createErr == ERROR_ALREADY_EXISTS);
    if (alreadyExisted != nullptr)
    {
        *alreadyExisted = existed;
    }
    return gp::Ok(NamedMutex(wil::unique_handle(rawMutex), existed));
}

bool NamedMutex::TryLock() noexcept
{
    const WaitResult waitRes = Lock(0U);
    return waitRes == WaitResult::Signaled || waitRes == WaitResult::Abandoned;
}

WaitResult NamedMutex::Lock(DWORD timeoutMs) noexcept
{
    if (!m_handle.is_valid())
    {
        return WaitResult::Failed;
    }
    return TranslateSingleWaitCode(::WaitForSingleObject(m_handle.get(), timeoutMs));
}

HRESULT NamedMutex::Unlock() noexcept
{
    if (!m_handle.is_valid())
    {
        return E_HANDLE;
    }
    if (::ReleaseMutex(m_handle.get()) == FALSE)
    {
        return gp::base::core::HResultFromLastError();
    }
    return S_OK;
}

WaitResult WaitAny(std::span<const HANDLE> handles, DWORD timeoutMs, DWORD* index) noexcept
{
    if (index != nullptr)
    {
        *index = (std::numeric_limits<DWORD>::max)();
    }

    if (handles.empty() || handles.size() > static_cast<size_t>(MAXIMUM_WAIT_OBJECTS))
    {
        return WaitResult::Failed;
    }

    for (const HANDLE item : handles)
    {
        if (item == nullptr || item == INVALID_HANDLE_VALUE)
        {
            return WaitResult::Failed;
        }
    }

    const DWORD count = static_cast<DWORD>(handles.size());
    const DWORD code = ::WaitForMultipleObjects(count, handles.data(), FALSE, timeoutMs);

    if (code >= WAIT_OBJECT_0 && code < (WAIT_OBJECT_0 + count))
    {
        if (index != nullptr)
        {
            *index = code - WAIT_OBJECT_0;
        }
        return WaitResult::Signaled;
    }

    if (code >= WAIT_ABANDONED_0 && code < (WAIT_ABANDONED_0 + count))
    {
        if (index != nullptr)
        {
            *index = code - WAIT_ABANDONED_0;
        }
        return WaitResult::Abandoned;
    }

    if (code == WAIT_TIMEOUT)
    {
        return WaitResult::Timeout;
    }

    return WaitResult::Failed;
}

} // namespace gp::base::ipc
