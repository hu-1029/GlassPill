#include "dll_notification.h"

#include <gp/base/log/log.h>

namespace gp::engine::symbols::detail
{
namespace
{

constexpr ULONG kLdrDllNotificationReasonLoaded = 1UL;

struct LdrDllLoadedNotificationData
{
    ULONG flags;
    const UNICODE_STRING* fullDllName;
    const UNICODE_STRING* baseDllName;
    PVOID dllBase;
    ULONG sizeOfImage;
};

struct LdrDllUnloadedNotificationData
{
    ULONG flags;
    const UNICODE_STRING* fullDllName;
    const UNICODE_STRING* baseDllName;
    PVOID dllBase;
    ULONG sizeOfImage;
};

union LdrDllNotificationData
{
    LdrDllLoadedNotificationData loaded;
    LdrDllUnloadedNotificationData unloaded;
};

using FnLdrDllNotificationCallback = VOID(CALLBACK*)(ULONG notificationReason,
                                                     const LdrDllNotificationData* notificationData, PVOID context);

using FnLdrRegisterDllNotification = NTSTATUS(NTAPI*)(ULONG flags, FnLdrDllNotificationCallback notificationFunction,
                                                      PVOID context, PVOID* cookie);

using FnLdrUnregisterDllNotification = NTSTATUS(NTAPI*)(PVOID cookie);

std::wstring_view ExtractUnicodeStringView(const UNICODE_STRING* str) noexcept
{
    if (str == nullptr || str->Buffer == nullptr || str->Length < sizeof(wchar_t))
    {
        return {};
    }
    return std::wstring_view(str->Buffer, str->Length / sizeof(wchar_t));
}

} // namespace

DllLoadNotification::~DllLoadNotification() noexcept
{
    Unregister();
}

HRESULT DllLoadNotification::Register(Callback callback, void* context) noexcept
{
    if (callback == nullptr)
    {
        return E_INVALIDARG;
    }
    if (m_cookie != nullptr)
    {
        return S_OK;
    }

    const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    if (ntdll == nullptr)
    {
        return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
    }

    const auto registerFn =
        reinterpret_cast<FnLdrRegisterDllNotification>(::GetProcAddress(ntdll, "LdrRegisterDllNotification"));
    const auto unregisterFn =
        reinterpret_cast<FnLdrUnregisterDllNotification>(::GetProcAddress(ntdll, "LdrUnregisterDllNotification"));
    if (registerFn == nullptr || unregisterFn == nullptr)
    {
        GP_LOG_ERROR("symbols", "ntdll LdrRegisterDllNotification unavailable");
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }

    m_callback = callback;
    m_context = context;

    auto rawCallback = [](ULONG reason, const LdrDllNotificationData* data, PVOID rawCtx) noexcept -> VOID {
        if (reason != kLdrDllNotificationReasonLoaded || data == nullptr || rawCtx == nullptr)
        {
            return;
        }
        const auto* self = static_cast<const DllLoadNotification*>(rawCtx);
        if (self->m_callback == nullptr)
        {
            return;
        }
        const std::wstring_view baseName = ExtractUnicodeStringView(data->loaded.baseDllName);
        const std::wstring_view fullName = ExtractUnicodeStringView(data->loaded.fullDllName);
        if (!baseName.empty() || !fullName.empty())
        {
            self->m_callback(self->m_context, baseName, fullName);
        }
    };

    PVOID cookie = nullptr;
    const NTSTATUS status = registerFn(0UL, rawCallback, this, &cookie);
    if (status < 0 || cookie == nullptr)
    {
        m_callback = nullptr;
        m_context = nullptr;
        GP_LOG_ERROR("symbols", "LdrRegisterDllNotification failed: status=0x{:08X}", static_cast<uint32_t>(status));
        return status < 0 ? HRESULT_FROM_NT(status) : E_FAIL;
    }

    m_cookie = cookie;
    m_unregisterFn = reinterpret_cast<void*>(unregisterFn);
    return S_OK;
}

void DllLoadNotification::Unregister() noexcept
{
    if (m_cookie != nullptr && m_unregisterFn != nullptr)
    {
        const auto unregisterFn = reinterpret_cast<FnLdrUnregisterDllNotification>(m_unregisterFn);
        (void)unregisterFn(m_cookie);
    }
    m_cookie = nullptr;
    m_unregisterFn = nullptr;
    m_callback = nullptr;
    m_context = nullptr;
}

} // namespace gp::engine::symbols::detail
