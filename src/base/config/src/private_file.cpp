#include <gp/base/config/private_file.h>
#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>

#include <wil/resource.h>
#include <wil/result.h>

// clang-format off
#include <wincrypt.h>
#include <dpapi.h>
// clang-format on

namespace gp::base::config
{
namespace
{
constexpr DWORD kLimit = 16U * 1024 * 1024;
using core::HResultFromLastError;

// 绑定用途，防止把另一份受保护的配置当作恢复记录读入。
DATA_BLOB Entropy(const std::wstring& path) noexcept
{
    return {static_cast<DWORD>(path.size() * sizeof(wchar_t)),
            reinterpret_cast<BYTE*>(const_cast<wchar_t*>(path.data()))};
}

class LockedFile final : public PrivateFile
{
  public:
    LockedFile(const std::wstring& path, wil::unique_hfile lock) : m_path(path), m_lock(std::move(lock)) {}

    gp::Result<std::vector<uint8_t>> Read() const noexcept override
    try
    {
        wil::unique_hfile file(::CreateFileW(m_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                             FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!file)
            return gp::Fail(HResultFromLastError());
        BY_HANDLE_FILE_INFORMATION info{};
        if (!::GetFileInformationByHandle(file.get(), &info))
            return gp::Fail(HResultFromLastError());
        if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            return gp::Fail(E_ACCESSDENIED);
        if (info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > kLimit)
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        std::vector<BYTE> bytes(info.nFileSizeLow);
        DWORD count = 0;
        if (!::ReadFile(file.get(), bytes.data(), info.nFileSizeLow, &count, nullptr))
            return gp::Fail(HResultFromLastError());
        if (count != info.nFileSizeLow)
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_HANDLE_EOF));

        DATA_BLOB input{count, bytes.data()}, output{};
        auto entropy = Entropy(m_path);
        if (!::CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        GP_SCOPE_EXIT
        {
            ::LocalFree(output.pbData);
        };
        if (!output.cbData || output.cbData > kLimit)
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        return gp::Ok(std::vector<uint8_t>(output.pbData, output.pbData + output.cbData));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }

    HRESULT Replace(std::span<const uint8_t> bytes) noexcept override
    try
    {
        if (bytes.empty() || bytes.size() > kLimit)
            return E_INVALIDARG;
        DATA_BLOB input{static_cast<DWORD>(bytes.size()), const_cast<BYTE*>(bytes.data())}, output{};
        auto entropy = Entropy(m_path);
        RETURN_IF_WIN32_BOOL_FALSE(
            ::CryptProtectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output));
        GP_SCOPE_EXIT
        {
            ::LocalFree(output.pbData);
        };
        if (output.cbData > kLimit)
            return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);

        // 锁仍在手。上次断电留下的临时文件绝不能作为已提交版本读取。
        const auto temp = m_path + L".new";
        if (!::DeleteFileW(temp.c_str()) && ::GetLastError() != ERROR_FILE_NOT_FOUND)
            return HResultFromLastError();
        auto cleanup = core::MakeScopeExit([&]() noexcept { (void)::DeleteFileW(temp.c_str()); });
        wil::unique_hfile file(
            ::CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!file)
            return HResultFromLastError();
        DWORD written = 0;
        RETURN_IF_WIN32_BOOL_FALSE(::WriteFile(file.get(), output.pbData, output.cbData, &written, nullptr));
        if (written != output.cbData)
            return HRESULT_FROM_WIN32(ERROR_DISK_FULL);
        RETURN_IF_WIN32_BOOL_FALSE(::FlushFileBuffers(file.get()));
        file.reset();
        RETURN_IF_WIN32_BOOL_FALSE(
            ::MoveFileExW(temp.c_str(), m_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
        cleanup.Dismiss();
        return S_OK;
    }
    CATCH_RETURN()

  private:
    std::wstring m_path;
    wil::unique_hfile m_lock;
};
} // namespace

gp::Result<std::unique_ptr<PrivateFile>> PrivateFile::Open(const std::wstring& path) noexcept
try
{
    if (path.empty() || path.find(L'\0') != std::wstring::npos)
        return gp::Fail(E_INVALIDARG);
    wil::unique_hfile lock(::CreateFileW((path + L".lock").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                         OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!lock)
    {
        const DWORD error = ::GetLastError();
        return gp::Fail(HRESULT_FROM_WIN32(error == ERROR_SHARING_VIOLATION ? ERROR_BUSY : error));
    }
    std::unique_ptr<PrivateFile> result = std::make_unique<LockedFile>(path, std::move(lock));
    return gp::Ok(std::move(result));
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}
} // namespace gp::base::config
