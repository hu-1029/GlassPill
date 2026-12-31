#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/os_info.h>
#include <gp/base/os/paths.h>
#include <gp/services/updater/updater.h>
#include <gp/services/updater/verifier.h>
#include <gp/version.h>

#include "internal.h"

#include <wil/resource.h>
#include <wil/result.h>

#include <array>
#include <vector>

namespace gp::services::updater
{
namespace
{
bool ValidPublisher(std::wstring_view publisher) noexcept
{
    return !base::core::Trim(publisher).empty() && publisher.find(L'\0') == std::wstring_view::npos;
}

HRESULT Download(const UpdatePackage& package, HANDLE file, const ProgressCallback& progress, std::stop_token token)
{
    uint64_t received = 0;
    RETURN_IF_FAILED(detail::GetHttps(
        package.url,
        [&](std::string_view bytes) -> HRESULT {
            if (bytes.size() > package.sizeBytes - received)
                return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
            DWORD written = 0;
            RETURN_IF_WIN32_BOOL_FALSE(
                ::WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr));
            if (written != bytes.size())
                return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
            received += written;
            if (progress)
                progress(received, package.sizeBytes);
            return S_OK;
        },
        token));
    return received == package.sizeBytes ? S_OK : HRESULT_FROM_WIN32(ERROR_HANDLE_EOF);
}

HRESULT VerifyPackage(const std::wstring& path, std::string_view hash, std::wstring_view publisher,
                      wil::unique_hfile& lock, std::stop_token token)
{
    if (token.stop_requested())
        return detail::kCancelled;
    lock.reset(::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    RETURN_LAST_ERROR_IF(!lock);
    BY_HANDLE_FILE_INFORMATION info{};
    RETURN_IF_WIN32_BOOL_FALSE(::GetFileInformationByHandle(lock.get(), &info));
    if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
        return E_ACCESSDENIED;
    // 拒绝目录联接等把本地更新路径重定向到其他位置的情况。
    std::wstring resolved(path.size() + 5, L'\0');
    const DWORD count =
        ::GetFinalPathNameByHandleW(lock.get(), resolved.data(), static_cast<DWORD>(resolved.size()), 0);
    RETURN_LAST_ERROR_IF(!count);
    if (count >= resolved.size() ||
        !base::core::EqualsIgnoreCase(std::wstring_view(resolved.data(), count), L"\\\\?\\" + path))
        return E_ACCESSDENIED;
    RETURN_IF_FAILED(VerifyFileSha256(path, hash));
    if (token.stop_requested())
        return detail::kCancelled;
    if (!publisher.empty())
        RETURN_IF_FAILED(VerifyAuthenticodeSignature(path, publisher));
    return token.stop_requested() ? detail::kCancelled : S_OK;
}

HRESULT StartMsi(const std::wstring& path, HANDLE lock, bool silent)
{
    std::array<wchar_t, MAX_PATH> system{};
    const auto length = ::GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
    RETURN_LAST_ERROR_IF(!length);
    if (length >= system.size())
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);

    const auto exe = std::wstring(system.data()) + L"\\msiexec.exe";
    auto command = L"\"" + exe + L"\" /i \"" + path + L"\" /norestart";
    if (silent)
        command += L" /qn";

    // 子进程只继承这个只读锁，避免 CreateProcess 返回后安装程序尚未打开 MSI 时被替换。
    SIZE_T bytes = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    RETURN_LAST_ERROR_IF(!bytes);
    std::vector<BYTE> buffer(bytes);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    RETURN_IF_WIN32_BOOL_FALSE(::InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes));
    const auto cleanup =
        base::core::MakeScopeExit([&]() noexcept { ::DeleteProcThreadAttributeList(startup.lpAttributeList); });
    RETURN_IF_WIN32_BOOL_FALSE(::SetHandleInformation(lock, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT));
    RETURN_IF_WIN32_BOOL_FALSE(::UpdateProcThreadAttribute(
        startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &lock, sizeof(lock), nullptr, nullptr));
    PROCESS_INFORMATION process{};
    RETURN_IF_WIN32_BOOL_FALSE(::CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                                                EXTENDED_STARTUPINFO_PRESENT, nullptr, system.data(),
                                                &startup.StartupInfo, &process));
    wil::unique_handle thread(process.hThread);
    wil::unique_handle installer(process.hProcess);
    return S_OK;
}
} // namespace

Result<std::optional<AvailableUpdate>> UpdateService::CheckAsync(const CheckOptions& options,
                                                                 std::stop_token stopToken) const noexcept
try
{
    if (stopToken.stop_requested())
        return Fail(detail::kCancelled);
    if (options.channel != "stable" && options.channel != "beta")
        return Fail(E_INVALIDARG);

    std::string json;
    const HRESULT hr = detail::GetHttps(
        options.manifestUrl,
        [&](std::string_view chunk) -> HRESULT {
            if (chunk.size() > detail::kManifestLimit - json.size())
                return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
            json.append(chunk);
            return S_OK;
        },
        stopToken);
    if (FAILED(hr))
        return Fail(hr);

    auto parsed = ParseManifest(json);
    GP_RETURN_IF_FAILED_RESULT(parsed);
    const auto& manifest = parsed.Value();
    if (manifest.channel != options.channel)
        return Fail(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
    auto os = base::os::QueryOsInfo();
    GP_RETURN_IF_FAILED_RESULT(os);
    const auto* package = manifest.PackageFor(os.Value().nativeMachine);
    if (stopToken.stop_requested())
        return Fail(detail::kCancelled);
    if (!package || !base::os::MeetsMinimumBuild(os.Value(), manifest.minOsBuild) ||
        !IsNewerVersion(options.currentVersion, manifest.latestVersion))
        return std::optional<AvailableUpdate>{};

    return std::optional{AvailableUpdate{manifest.latestVersion, manifest.releaseDate, manifest.releaseNotesZh,
                                         manifest.releaseNotesEn, *package}};
}
catch (...)
{
    return Fail(wil::ResultFromCaughtException());
}

Result<std::wstring> UpdateService::DownloadAndVerifyAsync(const AvailableUpdate& update,
                                                           const ProgressCallback& progressCallback,
                                                           std::stop_token stopToken) noexcept
try
{
    if (stopToken.stop_requested())
        return Fail(detail::kCancelled);
    if ((!ValidPublisher(m_publisher) && (!m_publisher.empty() || update.releaseProof.empty())) ||
        !detail::IsValidPackage(update.package))
        return Fail(E_INVALIDARG);
    // 回调可能改变调用方持有的对象，下载期间使用同一份元数据。
    auto package = update.package;
    auto proof = update.releaseProof;
    if (!proof.empty())
    {
        constexpr FileVersion current{GP_VERSION_MAJOR, GP_VERSION_MINOR, GP_VERSION_PATCH, GP_VERSION_BUILD};
        if (!IsNewerVersion(current, update.version))
            return Fail(E_ACCESSDENIED);
        const auto hr = detail::CheckProof(proof, package, update.version);
        if (FAILED(hr))
            return Fail(hr);
    }

    auto local = base::os::GetKnownFolder(FOLDERID_LocalAppData);
    GP_RETURN_IF_FAILED_RESULT(local);
    auto directory = base::os::EnsureDirectory(local.Value() + L"\\GlassPill\\updates");
    GP_RETURN_IF_FAILED_RESULT(directory);
    GUID id{};
    const HRESULT created = ::CoCreateGuid(&id);
    if (FAILED(created))
        return Fail(created);
    auto path = directory.Value() + L"\\GlassPill-" + base::core::FormatGuid(id) + L".msi";
    wil::unique_hfile file(
        ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!file)
        return Fail(base::core::HResultFromLastError());

    auto cleanup = base::core::MakeScopeExit([&]() noexcept {
        file.reset();
        LOG_IF_WIN32_BOOL_FALSE(::DeleteFileW(path.c_str()));
    });
    const HRESULT downloaded = Download(package, file.get(), progressCallback, stopToken);
    if (FAILED(downloaded))
        return Fail(downloaded);
    file.reset();
    const HRESULT verified = VerifyPackage(path, package.sha256, m_publisher, file, stopToken);
    if (FAILED(verified))
        return Fail(verified);

    m_verifiedPath = path;
    m_verifiedHash = std::move(package.sha256);
    m_verifiedProof = std::move(proof);
    cleanup.Dismiss();
    return path;
}
catch (const std::bad_alloc&)
{
    return Fail(E_OUTOFMEMORY);
}
catch (...)
{
    // 进度回调由调用方提供，任意异常也必须清理未验证的文件。
    return Fail(E_FAIL);
}

HRESULT UpdateService::LaunchInstaller(std::wstring_view msiPath, bool silent, std::stop_token stopToken) const noexcept
try
{
    if (msiPath.empty() || msiPath != m_verifiedPath || msiPath.find(L'"') != std::wstring_view::npos)
        return E_ACCESSDENIED;
    if (!m_verifiedProof.empty())
    {
        const auto manifest = detail::DecodeProof(m_verifiedProof);
        if (!manifest)
            return manifest.Error();
        const auto os = base::os::QueryOsInfo();
        if (!os)
            return os.Error();
        const auto* package = manifest.Value().PackageFor(os.Value().nativeMachine);
        if (!package || package->sha256 != m_verifiedHash || silent)
            return E_ACCESSDENIED;
    }
    else if (!ValidPublisher(m_publisher))
        return E_ACCESSDENIED;
    wil::unique_hfile lock;
    RETURN_IF_FAILED(VerifyPackage(m_verifiedPath, m_verifiedHash, m_publisher, lock, stopToken));
    return StartMsi(m_verifiedPath, lock.get(), silent);
}
CATCH_RETURN()
} // namespace gp::services::updater
