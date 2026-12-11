#include <gp/base/core/error.h>
#include <gp/base/core/strings.h>
#include <gp/base/ipc/security.h>

#include <wil/resource.h>

#include <cstddef>
#include <sddl.h>
#include <string>
#include <vector>

namespace gp::base::ipc
{

gp::Result<wil::unique_hlocal_security_descriptor> CreateCurrentUserOnlyDescriptor() noexcept
{
    wil::unique_handle token;
    if (::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, token.put()) == FALSE)
    {
        return gp::Fail(gp::base::core::HResultFromLastError());
    }

    DWORD neededBytes = 0U;
    (void)::GetTokenInformation(token.get(), TokenUser, nullptr, 0U, &neededBytes);
    if (neededBytes == 0U)
    {
        return gp::Fail(gp::base::core::HResultFromLastError());
    }

    try
    {
        std::vector<std::byte> tokenBuffer(static_cast<size_t>(neededBytes));
        if (::GetTokenInformation(token.get(), TokenUser, tokenBuffer.data(), neededBytes, &neededBytes) == FALSE)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }

        const auto* tokenUser = reinterpret_cast<const TOKEN_USER*>(tokenBuffer.data());
        if (tokenUser->User.Sid == nullptr || ::IsValidSid(tokenUser->User.Sid) == FALSE)
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_INVALID_SID));
        }

        wil::unique_hlocal_string sidString;
        if (::ConvertSidToStringSidW(tokenUser->User.Sid, sidString.put()) == FALSE || sidString.get() == nullptr)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }

        // D:P 开启保护型 DACL 阻断父级权限继承；仅授予 SYSTEM (SY) 与当前用户 SID 完全访问 (GA)
        std::wstring sddl = L"D:P(A;;GA;;;SY)";
        if (!gp::base::core::EqualsIgnoreCase(sidString.get(), L"S-1-5-18"))
        {
            sddl.append(L"(A;;GA;;;");
            sddl.append(sidString.get());
            sddl.append(L")");
        }

        PSECURITY_DESCRIPTOR rawSd = nullptr;
        const wchar_t* sddlPtr = sddl.c_str();
        if (::ConvertStringSecurityDescriptorToSecurityDescriptorW(sddlPtr, SDDL_REVISION_1, &rawSd, nullptr) == FALSE)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }
        if (rawSd == nullptr)
        {
            return gp::Fail(E_UNEXPECTED);
        }

        return gp::Ok(wil::unique_hlocal_security_descriptor(rawSd));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

} // namespace gp::base::ipc
