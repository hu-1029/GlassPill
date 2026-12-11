#include <gp/base/core/error.h>
#include <gp/base/core/win32.h>
#include <gp/base/os/file_version.h>

#include <cstddef>
#include <string>
#include <vector>
#include <winver.h>

namespace gp::base::os
{

gp::Result<FileVersion> GetFileVersion(std::wstring_view path) noexcept
{
    if (path.empty())
    {
        return gp::Fail(E_INVALIDARG);
    }

    try
    {
        const std::wstring pathStr(path);
        DWORD unusedHandle = 0;
        const DWORD infoSize = ::GetFileVersionInfoSizeW(pathStr.c_str(), &unusedHandle);
        if (infoSize == 0)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }

        std::vector<std::byte> buffer(static_cast<size_t>(infoSize));
        if (::GetFileVersionInfoW(pathStr.c_str(), 0, infoSize, buffer.data()) == FALSE)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }

        VS_FIXEDFILEINFO* fixedInfo = nullptr;
        UINT fixedLen = 0;
        if (::VerQueryValueW(buffer.data(), L"\\", reinterpret_cast<LPVOID*>(&fixedInfo), &fixedLen) == FALSE ||
            fixedInfo == nullptr || fixedLen < sizeof(VS_FIXEDFILEINFO))
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_RESOURCE_DATA_NOT_FOUND));
        }

        if (fixedInfo->dwSignature != VS_FFI_SIGNATURE)
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        }

        FileVersion version;
        version.major = HIWORD(fixedInfo->dwFileVersionMS);
        version.minor = LOWORD(fixedInfo->dwFileVersionMS);
        version.build = HIWORD(fixedInfo->dwFileVersionLS);
        version.revision = LOWORD(fixedInfo->dwFileVersionLS);
        return gp::Ok(version);
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

} // namespace gp::base::os
