#include "diagnostics.h"

#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/paths.h>

#include <wil/resource.h>
#include <wil/result.h>

#include <format>
#include <nlohmann/json.hpp>
#include <tlhelp32.h>
#include <winver.h>

namespace gp::engine::runtime
{
namespace
{
using Json = nlohmann::json;

// 直接从已加载映像读取版本，避免在 explorer 中逐一打开文件或访问网络路径。
Json LoadedVersion(HMODULE address)
{
    HMODULE module = nullptr;
    if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(address), &module))
        return nullptr;
    GP_SCOPE_EXIT
    {
        ::FreeLibrary(module);
    };
    const auto resource = ::FindResourceW(module, MAKEINTRESOURCEW(VS_VERSION_INFO), RT_VERSION);
    const auto bytes = resource ? ::LoadResource(module, resource) : nullptr;
    const auto data = bytes ? ::LockResource(bytes) : nullptr;
    VS_FIXEDFILEINFO* info = nullptr;
    UINT size = 0;
    if (!data || !::VerQueryValueW(data, L"\\", reinterpret_cast<void**>(&info), &size) || !info ||
        size < sizeof(*info) || info->dwSignature != VS_FFI_SIGNATURE)
        return nullptr;
    return std::format("{}.{}.{}.{}", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
                       HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
}

Json LoadedModules()
{
    wil::unique_hfile snapshot(::CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, ::GetCurrentProcessId()));
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!snapshot || !::Module32FirstW(snapshot.get(), &entry))
        return nullptr;
    auto modules = Json::array();
    do
    {
        modules.push_back(
            {{"name", base::core::WideToUtf8(entry.szModule)}, {"version", LoadedVersion(entry.hModule)}});
    } while (::Module32NextW(snapshot.get(), &entry));
    return modules;
}
} // namespace

HRESULT WriteDiagnostics(std::wstring_view directory, uint64_t sequence, const contracts::ipc::EngineSection& state,
                         const ServiceRegistry& services, const RuntimeOptions& options) noexcept
try
{
    auto json = options.diagnosticDetails ? Json::parse(options.diagnosticDetails(services)) : Json::object();
    json["enginePid"] = state.enginePid;
    json["commandSeq"] = sequence;
    json["status"] = state.status;
    json["safeModeReason"] = state.safeModeReason;
    json["modules"] = LoadedModules();
    const auto contents = json.dump(2);
    RETURN_HR_IF(E_INVALIDARG, directory.empty() || contents.size() > MAXDWORD);
    auto folder = base::os::EnsureDirectory(directory);
    RETURN_IF_FAILED(folder.Error());
    const auto path = base::os::JoinPath(folder.Value(), contracts::ipc::kDiagnosticsSnapshot);
    RETURN_HR_IF(E_OUTOFMEMORY, path.empty());
    const auto temp = path + std::format(L".{}.{}.tmp", state.enginePid, sequence);
    wil::unique_hfile file(
        ::CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    RETURN_LAST_ERROR_IF(!file);
    // 仅在整个文件写完并替换成功后由运行时发布回执。
    auto cleanup = base::core::MakeScopeExit([&] {
        file.reset();
        ::DeleteFileW(temp.c_str());
    });
    DWORD written = 0;
    RETURN_IF_WIN32_BOOL_FALSE(
        ::WriteFile(file.get(), contents.data(), static_cast<DWORD>(contents.size()), &written, nullptr));
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT), written != contents.size());
    file.reset();
    RETURN_IF_WIN32_BOOL_FALSE(::MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING));
    cleanup.Dismiss();
    return S_OK;
}
CATCH_RETURN()
} // namespace gp::engine::runtime
