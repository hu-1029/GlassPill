#include <gp/base/os/module.h>

extern "C" IMAGE_DOS_HEADER __ImageBase;

namespace gp::base::os
{

namespace
{

constexpr size_t kInitialPathCapacity = 512U;
constexpr size_t kMaxPathCapacity = 65536U;

} // namespace

HMODULE GetCurrentModule() noexcept
{
    return reinterpret_cast<HMODULE>(&__ImageBase);
}

gp::Result<std::wstring> GetModulePath(HMODULE module) noexcept
{
    try
    {
        size_t capacity = kInitialPathCapacity;
        while (capacity <= kMaxPathCapacity)
        {
            std::wstring buffer(capacity, L'\0');
            ::SetLastError(ERROR_SUCCESS);
            const DWORD written = ::GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(capacity));
            const DWORD err = ::GetLastError();

            if (written == 0)
            {
                return gp::Fail(err != ERROR_SUCCESS ? HRESULT_FROM_WIN32(err) : E_FAIL);
            }

            if (static_cast<size_t>(written) < capacity && err != ERROR_INSUFFICIENT_BUFFER)
            {
                buffer.resize(static_cast<size_t>(written));
                return gp::Ok(std::move(buffer));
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

gp::Result<std::wstring> GetModuleDirectory(HMODULE module) noexcept
{
    auto pathRes = GetModulePath(module);
    GP_RETURN_IF_FAILED_RESULT(pathRes);

    try
    {
        const std::wstring& fullPath = pathRes.Value();
        const size_t sep = fullPath.find_last_of(L"\\/");
        if (sep == std::wstring::npos)
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND));
        }

        // 保留驱动器根目录末尾反斜杠（如 L"C:\\"）
        if (sep == 2U && fullPath[1] == L':')
        {
            return gp::Ok(fullPath.substr(0, 3U));
        }
        return gp::Ok(fullPath.substr(0, sep));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

} // namespace gp::base::os
