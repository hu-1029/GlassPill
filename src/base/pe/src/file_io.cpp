#include "file_io.h"

#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/paths.h>

#include <atomic>
#include <cstddef>
#include <format>
#include <sddl.h>
#include <vector>

namespace gp::base::pe::detail
{

namespace
{

constexpr uint64_t kMaxTextFileBytes = 64ULL * 1024ULL * 1024ULL;
constexpr uint32_t kReplaceRetryCount = 5U;
constexpr DWORD kReplaceRetrySleepMs = 5U;

std::atomic<uint32_t> g_tempFileCounter{0U};

gp::Result<wil::unique_hlocal_security_descriptor> BuildCurrentUserDescriptor() noexcept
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
        std::vector<std::byte> buffer(static_cast<size_t>(neededBytes));
        if (::GetTokenInformation(token.get(), TokenUser, buffer.data(), neededBytes, &neededBytes) == FALSE)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }

        const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
        if (user->User.Sid == nullptr || ::IsValidSid(user->User.Sid) == FALSE)
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_INVALID_SID));
        }

        wil::unique_hlocal_string sidText;
        if (::ConvertSidToStringSidW(user->User.Sid, sidText.put()) == FALSE || sidText.get() == nullptr)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }

        std::wstring sddl = L"D:P(A;;GA;;;SY)";
        if (!gp::base::core::EqualsIgnoreCase(sidText.get(), L"S-1-5-18"))
        {
            sddl.append(L"(A;;GA;;;");
            sddl.append(sidText.get());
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

std::wstring_view ExtractParentDirectory(std::wstring_view path) noexcept
{
    const size_t sepPos = path.find_last_of(L"\\/");
    if (sepPos == std::wstring_view::npos)
    {
        return {};
    }
    if (sepPos == 2U && path.size() >= 3U && path[1] == L':')
    {
        return path.substr(0U, 3U);
    }
    return path.substr(0U, sepPos);
}

} // namespace

ScopedNamedMutex::~ScopedNamedMutex() noexcept
{
    if (m_locked && m_mutex.is_valid())
    {
        (void)::ReleaseMutex(m_mutex.get());
    }
}

HRESULT ScopedNamedMutex::Acquire(std::wstring_view mutexName, DWORD timeoutMs) noexcept
{
    if (mutexName.empty())
    {
        return S_OK;
    }
    if (mutexName.find(L'\0') != std::wstring_view::npos)
    {
        return E_INVALIDARG;
    }

    try
    {
        const std::wstring nameStr(mutexName);
        auto sdRes = BuildCurrentUserDescriptor();
        if (sdRes.Failed())
        {
            return sdRes.Error();
        }

        SECURITY_ATTRIBUTES sa = {};
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = sdRes.Value().get();
        sa.bInheritHandle = FALSE;

        HANDLE rawMutex = ::CreateMutexW(&sa, FALSE, nameStr.c_str());
        if (rawMutex == nullptr)
        {
            return gp::base::core::HResultFromLastError();
        }

        wil::unique_handle mutex(rawMutex);
        const DWORD waitCode = ::WaitForSingleObject(mutex.get(), timeoutMs);
        if (waitCode == WAIT_OBJECT_0 || waitCode == WAIT_ABANDONED)
        {
            m_mutex = std::move(mutex);
            m_locked = true;
            return S_OK;
        }
        if (waitCode == WAIT_TIMEOUT)
        {
            return HRESULT_FROM_WIN32(WAIT_TIMEOUT);
        }
        return gp::base::core::HResultFromLastError();
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

uint32_t ComputeCrc32(std::string_view data) noexcept
{
    uint32_t crc = 0xFFFFFFFFU;
    for (const char ch : data)
    {
        crc ^= static_cast<uint32_t>(static_cast<uint8_t>(ch));
        for (uint32_t bit = 0U; bit < 8U; ++bit)
        {
            const uint32_t mask = (crc & 1U) != 0U ? 0xEDB88320U : 0U;
            crc = (crc >> 1U) ^ mask;
        }
    }
    return ~crc;
}

gp::Result<std::string> ReadUtf8File(std::wstring_view path) noexcept
{
    if (path.empty() || path.find(L'\0') != std::wstring_view::npos)
    {
        return gp::Fail(E_INVALIDARG);
    }

    try
    {
        const std::wstring pathStr(path);
        constexpr DWORD kShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        constexpr DWORD kFlags = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN;
        HANDLE rawFile = ::CreateFileW(pathStr.c_str(), GENERIC_READ, kShare, nullptr, OPEN_EXISTING, kFlags, nullptr);
        if (rawFile == INVALID_HANDLE_VALUE || rawFile == nullptr)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }
        wil::unique_handle file(rawFile);

        LARGE_INTEGER fileSize = {};
        if (::GetFileSizeEx(file.get(), &fileSize) == FALSE)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }
        if (fileSize.QuadPart < 0LL || static_cast<uint64_t>(fileSize.QuadPart) > kMaxTextFileBytes)
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE));
        }

        const size_t totalBytes = static_cast<size_t>(fileSize.QuadPart);
        std::string content(totalBytes, '\0');
        size_t offset = 0U;
        while (offset < totalBytes)
        {
            const DWORD toRead = static_cast<DWORD>(totalBytes - offset);
            DWORD bytesRead = 0U;
            if (::ReadFile(file.get(), content.data() + offset, toRead, &bytesRead, nullptr) == FALSE)
            {
                return gp::Fail(gp::base::core::HResultFromLastError());
            }
            if (bytesRead == 0U)
            {
                content.resize(offset);
                break;
            }
            offset += static_cast<size_t>(bytesRead);
        }
        return gp::Ok(std::move(content));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

HRESULT WriteUtf8FileAtomically(std::wstring_view path, std::string_view content) noexcept
{
    if (path.empty() || path.find(L'\0') != std::wstring_view::npos)
    {
        return E_INVALIDARG;
    }

    const std::wstring_view parentDir = ExtractParentDirectory(path);
    if (!parentDir.empty())
    {
        auto dirRes = gp::base::os::EnsureDirectory(parentDir);
        if (dirRes.Failed())
        {
            return dirRes.Error();
        }
    }

    try
    {
        const std::wstring targetPath(path);
        const uint32_t seq = g_tempFileCounter.fetch_add(1U, std::memory_order_relaxed) + 1U;
        const std::wstring tempPath =
            std::format(L"{}.tmp.{}.{}.{}", targetPath, ::GetCurrentProcessId(), ::GetCurrentThreadId(), seq);

        auto cleanupTemp = gp::base::core::MakeScopeExit([&]() noexcept { (void)::DeleteFileW(tempPath.c_str()); });

        {
            const wchar_t* tmpPtr = tempPath.c_str();
            constexpr DWORD kAttr = FILE_ATTRIBUTE_NORMAL;
            HANDLE rawTemp = ::CreateFileW(tmpPtr, GENERIC_WRITE, 0U, nullptr, CREATE_ALWAYS, kAttr, nullptr);
            if (rawTemp == INVALID_HANDLE_VALUE || rawTemp == nullptr)
            {
                return gp::base::core::HResultFromLastError();
            }
            wil::unique_handle tempFile(rawTemp);

            size_t offset = 0U;
            while (offset < content.size())
            {
                const size_t remaining = content.size() - offset;
                const DWORD chunk = remaining > 0x40000000U ? 0x40000000U : static_cast<DWORD>(remaining);
                DWORD written = 0U;
                if (::WriteFile(tempFile.get(), content.data() + offset, chunk, &written, nullptr) == FALSE)
                {
                    return gp::base::core::HResultFromLastError();
                }
                if (written == 0U)
                {
                    return E_UNEXPECTED;
                }
                offset += static_cast<size_t>(written);
            }

            if (::FlushFileBuffers(tempFile.get()) == FALSE)
            {
                return gp::base::core::HResultFromLastError();
            }
        }

        constexpr DWORD kMoveFlags = MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH;
        for (uint32_t attempt = 0U; attempt < kReplaceRetryCount; ++attempt)
        {
            if (::MoveFileExW(tempPath.c_str(), targetPath.c_str(), kMoveFlags) != FALSE)
            {
                cleanupTemp.Dismiss();
                return S_OK;
            }

            const DWORD err = ::GetLastError();
            const bool transientLock = (err == ERROR_SHARING_VIOLATION || err == ERROR_ACCESS_DENIED);
            if (!transientLock || (attempt + 1U) == kReplaceRetryCount)
            {
                return err != ERROR_SUCCESS ? HRESULT_FROM_WIN32(err) : E_FAIL;
            }
            ::Sleep(kReplaceRetrySleepMs);
        }

        return E_FAIL;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

} // namespace gp::base::pe::detail
