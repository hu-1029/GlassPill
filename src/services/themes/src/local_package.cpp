#include <gp/services/themes/local_package.h>

#include <wil/resource.h>

#include <string_view>

namespace gp::services::themes
{
gp::Result<contracts::settings::ThemePreview> PreviewLocalPackage(
    HANDLE file, std::span<const contracts::settings::ThemeModule> modules,
    std::span<const contracts::settings::CapabilityProbe> probes) noexcept
try
{
    if (!file || file == INVALID_HANDLE_VALUE || ::GetFileType(file) != FILE_TYPE_DISK)
        return gp::Fail(E_INVALIDARG);
    // 仅允许有本地卷 GUID 的常规文件，拒绝共享目录、脱机占位和重解析点。
    FILE_ATTRIBUTE_TAG_INFO info{};
    if (!::GetFileInformationByHandleEx(file, FileAttributeTagInfo, &info, sizeof(info)))
        return gp::Fail(HRESULT_FROM_WIN32(::GetLastError()));
    if (info.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE |
                               FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN))
        return gp::Fail(E_ACCESSDENIED);
    wchar_t path[MAX_PATH]{};
    const DWORD length = ::GetFinalPathNameByHandleW(file, path, MAX_PATH, VOLUME_NAME_GUID | FILE_NAME_OPENED);
    if (!length || length >= MAX_PATH || !std::wstring_view(path, length).starts_with(L"\\\\?\\Volume{") ||
        std::wstring_view(path, length).find(L':') != std::wstring_view::npos)
        return gp::Fail(E_ACCESSDENIED);

    wil::unique_hfile input(::ReOpenFile(file, GENERIC_READ, FILE_SHARE_READ, FILE_FLAG_SEQUENTIAL_SCAN));
    if (!input)
        return gp::Fail(HRESULT_FROM_WIN32(::GetLastError()));
    LARGE_INTEGER size{};
    if (!::GetFileSizeEx(input.get(), &size))
        return gp::Fail(HRESULT_FROM_WIN32(::GetLastError()));
    if (size.QuadPart > base::config::kPackageLimit)
        return gp::Fail(base::config::kPackageTooLarge);
    if (size.QuadPart <= 0)
        return gp::Fail(base::config::kBadPackage);
    base::config::PackageBytes bytes(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    if (!::ReadFile(input.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr))
        return gp::Fail(HRESULT_FROM_WIN32(::GetLastError()));
    if (read != bytes.size())
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_HANDLE_EOF));
    return contracts::settings::PreviewTheme(bytes, modules, probes);
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}
} // namespace gp::services::themes
