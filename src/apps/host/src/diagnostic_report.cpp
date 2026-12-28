#include "diagnostic_report.h"

#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/module.h>
#include <gp/base/os/os_info.h>
#include <gp/base/os/paths.h>
#include <gp/contracts/ids/ids.h>
#include <gp/contracts/settings/general.h>
#include <gp/contracts/settings/schema.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/contracts/settings/updates.h>
#include <gp/services/injector/injector.h>
#include <gp/services/registration/registration.h>
#include <gp/version.h>

#include "conflict_detector.h"
#include "diagnostic_archive.h"

#include <wil/resource.h>
#include <wil/result.h>

#include <algorithm>
#include <filesystem>
#include <format>
#include <lmcons.h>
#include <nlohmann/json.hpp>
#include <optional>
#include <shellscalingapi.h>
#include <type_traits>

namespace gp::apps::host
{
namespace
{
using Json = nlohmann::json;
using base::core::WideToUtf8;
namespace fs = std::filesystem;
namespace ids = contracts::ids;

PrivacyNames CurrentNames()
{
    wchar_t user[UNLEN + 1]{};
    wchar_t pc[MAX_COMPUTERNAME_LENGTH + 1]{};
    wchar_t dns[256]{};
    DWORD size = static_cast<DWORD>(std::size(user));
    THROW_IF_WIN32_BOOL_FALSE(::GetUserNameW(user, &size));
    size = static_cast<DWORD>(std::size(pc));
    THROW_IF_WIN32_BOOL_FALSE(::GetComputerNameW(pc, &size));
    size = static_cast<DWORD>(std::size(dns));
    THROW_IF_WIN32_BOOL_FALSE(::GetComputerNameExW(ComputerNameDnsHostname, dns, &size));
    auto profile = base::os::GetKnownFolder(FOLDERID_Profile);
    THROW_IF_FAILED(profile.Error());
    return {user, pc, fs::path(profile.Value()).filename().wstring(), dns};
}

// 在 JSON 编码前处理字符串值，避免短用户名破坏键名、数字或转义序列。
void AddJson(DiagnosticArchive& archive, const PrivacyNames& names, std::string_view name, Json value)
{
    const auto clean = [&](const auto& self, Json& node) -> void {
        if (node.is_string())
            node = names.Redact(node.get_ref<const std::string&>());
        else if (node.is_structured())
            for (auto& child : node)
                self(self, child);
    };
    clean(clean, value);
    archive.Add(name, value.dump(2));
}

Json Settings()
{
    using namespace contracts::settings;
    namespace bar = taskbar_transparency;
    base::config::ConfigStore store(base::config::CreateRegistryBackend(HKEY_CURRENT_USER, ids::kRegistryRoot));
    THROW_HR_IF(E_OUTOFMEMORY, !store.Backend());
    Json result = {{"SchemaVersion", kSchemaVersion}};
    const auto add = [&](const auto& key) {
        auto& item = result[WideToUtf8(key.section)][WideToUtf8(key.key)];
        auto value = store.Get(key);
        if constexpr (std::is_same_v<decltype(value), base::config::Color>)
            item = base::config::ColorToArgb(value);
        else if constexpr (std::is_same_v<decltype(value), std::wstring>)
            item = WideToUtf8(value);
        else
            item = value;
    };
    add(general::kEnabled);
    add(general::kLanguage);
    add(general::kLogLevel);
    add(general::kForceSafeMode);
    add(general::kEarlyAttachMode);
    add(general::kCheckUpdates);
    add(general::kSafeModeExitRequest);
    add(updates::kLastCheckUtc);
    add(updates::kAvailableFor);
    add(bar::kEnabled);
    add(bar::kShape);
    add(bar::kExpandToFullOnMaximize);
    add(bar::kCapsuleCornerRadius);
    add(bar::kCapsuleFloatMargin);
    add(bar::kCapsuleHorizontalPadding);
    add(bar::kCapsuleBorderColor);
    add(bar::kHideBorder);
    add(bar::kApplyToSecondary);
    add(bar::kTransitionMs);
    for (size_t i = 0; i < kTaskbarStateCount; ++i)
    {
        const auto state = static_cast<TaskbarState>(i);
        add(bar::EffectSetting(state));
        add(bar::ColorSetting(state));
        add(bar::OverrideSetting(state));
    }
    return result;
}

BOOL CALLBACK AddMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM context) noexcept
try
{
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!::GetMonitorInfoW(monitor, &info))
        return TRUE;
    UINT x = 0, y = 0;
    const auto hr = ::GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y);
    const auto& rect = info.rcMonitor;
    reinterpret_cast<Json*>(context)->push_back({{"primary", (info.dwFlags & MONITORINFOF_PRIMARY) != 0},
                                                 {"width", rect.right - rect.left},
                                                 {"height", rect.bottom - rect.top},
                                                 {"dpiX", x},
                                                 {"dpiY", y},
                                                 {"dpiResult", hr}});
    return TRUE;
}
catch (...)
{
    return FALSE;
}

Json System()
{
    Json result = {{"version", GP_VERSION_STRING}};
    const auto os = base::os::QueryOsInfo();
    if (os)
    {
        const auto& v = os.Value();
        result["windows"] = {{"major", v.major},
                             {"minor", v.minor},
                             {"build", v.build},
                             {"ubr", v.ubr},
                             {"displayVersion", WideToUtf8(v.displayVersion)},
                             {"edition", WideToUtf8(v.editionId)},
                             {"machine", v.nativeMachine}};
    }
    auto& monitors = result["monitors"] = Json::array();
    if (!::EnumDisplayMonitors(nullptr, nullptr, AddMonitor, reinterpret_cast<LPARAM>(&monitors)))
        result["monitorScanIncomplete"] = true;
    const auto directory = base::os::GetModuleDirectory(nullptr);
    if (directory)
    {
        const auto reg =
            services::registration::QueryRegistration(base::os::JoinPath(directory.Value(), ids::kLoaderDllName));
        result["registrationResult"] = reg.Error();
        if (reg)
        {
            const auto& r = reg.Value();
            result["registration"] = {{"comRegistered", r.comRegistered},
                                      {"ssoRegistered", r.ssoRegistered},
                                      {"pathMatches", r.pathMatches},
                                      {"elevatedRequired", r.elevatedRequired}};
        }
    }
    const auto pid = services::injector::FindShellExplorerPid();
    const auto scan = DetectLiveConflicts(pid ? pid.Value() : 0U);
    result["conflictFlags"] = scan.flags;
    auto& conflicts = result["conflicts"] = Json::array();
    for (const auto& item : scan.conflicts)
        conflicts.push_back(WideToUtf8(item.displayName));
    return result;
}

template <size_t N> std::string Text(const char (&value)[N])
{
    return std::string(value, std::find(value, value + N, '\0'));
}

Json SharedState(const DiagnosticRequest& request)
{
    if (!request.available)
        return {{"available", false}};
    const auto& h = request.host;
    const auto& e = request.engine;
    auto features = Json::array();
    for (size_t i = 0; i < e.featureCount; ++i)
    {
        const auto& f = e.features[i];
        features.push_back({{"id", Text(f.id)}, {"status", f.status}, {"lastError", f.lastError}});
    }
    return {{"available", true},
            {"protocol", contracts::ipc::kSharedStateVersion},
            {"host",
             {{"pid", h.hostPid},
              {"version", h.hostVersion},
              {"commandSeq", h.commandSeq},
              {"command", h.command},
              {"conflictFlags", h.conflictFlags}}},
            {"engine",
             {{"pid", e.enginePid},
              {"version", e.engineVersion},
              {"status", e.status},
              {"safeModeReason", e.safeModeReason},
              {"loadPath", e.loadPath},
              {"commandAckSeq", e.commandAckSeq},
              {"statusSeq", e.statusSeq},
              {"lastError", e.lastError},
              {"lastErrorSource", Text(e.lastErrorSource)},
              {"features", std::move(features)}}}};
}

// 只读取产品生成的普通 UTF-8 文本，拒绝重解析点、硬链接和异常大的输入。
std::optional<std::string> ReadText(const fs::path& path, size_t& remaining)
{
    wil::unique_hfile file(::CreateFileW(path.c_str(), GENERIC_READ,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                         FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file || !::GetFileInformationByHandle(file.get(), &info) || info.nNumberOfLinks != 1 ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) || info.nFileSizeHigh ||
        info.nFileSizeLow > remaining)
        return {};
    std::string text(info.nFileSizeLow, '\0');
    DWORD read = 0;
    if (!::ReadFile(file.get(), text.data(), info.nFileSizeLow, &read, nullptr) || read != info.nFileSizeLow ||
        text.find('\0') != std::string::npos)
        return {};
    remaining -= read;
    return text;
}

bool PlainDirectory(const fs::path& path)
{
    const DWORD attr = ::GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) &&
           !(attr & FILE_ATTRIBUTE_REPARSE_POINT);
}

void AddLogs(DiagnosticArchive& archive, const PrivacyNames& names, const fs::path& folder, std::wstring_view extension,
             size_t& remaining, size_t& omitted)
{
    if (!PlainDirectory(folder))
        return;
    std::error_code error;
    size_t index = 0;
    const bool crash = extension == L".txt";
    for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
    {
        const auto& path = it->path();
        if (!base::core::EqualsIgnoreCase(path.extension().native(), extension))
            continue;
        auto text = ReadText(path, remaining);
        if (!text)
        {
            ++omitted;
            continue;
        }
        // 不将任意磁盘文件名带入压缩包。
        const auto stem = path.stem().wstring();
        const auto role = stem.starts_with(L"engine")     ? "engine"
                          : stem.starts_with(L"host")     ? "host"
                          : stem.starts_with(L"settings") ? "settings"
                                                          : "other";
        const auto name = std::format("{}/{}-{}.{}", crash ? "crashes" : "logs", role, ++index, crash ? "txt" : "log");
        archive.Add(name, names.Redact(*text));
    }
    if (error)
        ++omitted;
}

HRESULT Save(const std::string& zip, std::wstring& destination)
{
    const auto desktop = base::os::GetKnownFolder(FOLDERID_Desktop);
    RETURN_IF_FAILED(desktop.Error());
    SYSTEMTIME now{};
    ::GetLocalTime(&now);
    const auto name = std::format(L"GlassPill-Diagnostics-{:04}{:02}{:02}-{:02}{:02}{:02}-{:03}.zip", now.wYear,
                                  now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds);
    destination = base::os::JoinPath(desktop.Value(), name);
    wil::unique_hfile file(
        ::CreateFileW(destination.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    RETURN_LAST_ERROR_IF(!file);
    auto cleanup = base::core::MakeScopeExit([&] {
        file.reset();
        ::DeleteFileW(destination.c_str());
    });
    DWORD written = 0;
    RETURN_IF_WIN32_BOOL_FALSE(::WriteFile(file.get(), zip.data(), static_cast<DWORD>(zip.size()), &written, nullptr));
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT), written != zip.size());
    RETURN_IF_WIN32_BOOL_FALSE(::FlushFileBuffers(file.get()));
    cleanup.Dismiss();
    return S_OK;
}
} // namespace

HRESULT ExportReport(DiagnosticRequest& request, std::wstring& destination) noexcept
try
{
    const auto hr = request.Wait();
    const auto names = CurrentNames();
    const auto local = base::os::GetKnownFolder(FOLDERID_LocalAppData);
    RETURN_IF_FAILED(local.Error());
    const auto root = fs::path(local.Value()) / ids::kAppDataFolder;
    const auto logs = root / ids::kLogsFolder;
    DiagnosticArchive archive;
    Json state = SharedState(request);
    state["dumpResult"] = hr;
    bool included = false;
    size_t remaining = 128U * 1024U * 1024U;
    size_t omitted = 0;
    if (PlainDirectory(root))
    {
        if (hr == S_OK && PlainDirectory(logs))
        {
            if (auto text = ReadText(logs / contracts::ipc::kDiagnosticsSnapshot, remaining))
            {
                auto data = Json::parse(*text, nullptr, false);
                if (data.is_object() && data.contains("commandSeq") && data["commandSeq"] == request.sequence &&
                    data.contains("enginePid") && data["enginePid"] == request.engine.enginePid)
                {
                    AddJson(archive, names, "engine-diag-snapshot.json", std::move(data));
                    included = true;
                }
            }
        }
        AddLogs(archive, names, logs, L".log", remaining, omitted);
        AddLogs(archive, names, root / ids::kCrashFolder, L".txt", remaining, omitted);
    }
    state["snapshotIncluded"] = included;
    state["omittedFiles"] = omitted;
    AddJson(archive, names, "shared-state.json", std::move(state));
    AddJson(archive, names, "system.json", System());
    AddJson(archive, names, "settings.json", Settings());
    RETURN_IF_FAILED(Save(std::move(archive).Finish(), destination));
    return omitted || (request.sequence && !included) ? S_FALSE : S_OK;
}
CATCH_RETURN()
} // namespace gp::apps::host
