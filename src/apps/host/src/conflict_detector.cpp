#include "conflict_detector.h"

#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>

#include "host_text.h"

#include <wil/resource.h>

#include <algorithm>
#include <array>
#include <psapi.h>
#include <tlhelp32.h>
#include <utility>

namespace gp::apps::host
{
namespace
{

namespace ipc = gp::contracts::ipc;

enum class ModuleMatchKind
{
    ExactFileName,       // 模块文件名精确匹配（忽略大小写）
    PrefixAndDllSuffix,  // 模块文件名以 pattern 开头且以 .dll 结尾（忽略大小写）
    PathContains,        // 规范化完整路径包含小写 pattern（用于识别 Windhawk 等注入目录）
    NonSystemWindowsDll, // 同名系统代理 DLL 且不位于 Windows\System32 / SysWOW64 / WinSxS
};

struct ModuleConflictRule
{
    uint32_t flag;
    std::wstring_view displayName;
    ModuleMatchKind matchKind;
    std::wstring_view pattern;
};

struct ProcessConflictRule
{
    uint32_t flag;
    std::wstring_view displayName;
    std::wstring_view processName;
};

// 集中维护的 explorer 模块冲突规则表（修改或新增规则只需调整此处与下方进程规则表）。
constexpr std::array<ModuleConflictRule, 8U> kModuleConflictRules = {{
    {ipc::kConflictStartAllBack, L"StartAllBack", ModuleMatchKind::ExactFileName, L"StartAllBackX64.dll"},
    {ipc::kConflictStartAllBack, L"StartAllBack", ModuleMatchKind::ExactFileName, L"StartAllBackA64.dll"},
    {ipc::kConflictStartAllBack, L"StartAllBack", ModuleMatchKind::PrefixAndDllSuffix, L"StartAllBack"},
    {ipc::kConflictExplorerPatcher, L"ExplorerPatcher", ModuleMatchKind::NonSystemWindowsDll, L"dxgi.dll"},
    {ipc::kConflictExplorerPatcher, L"ExplorerPatcher", ModuleMatchKind::PrefixAndDllSuffix, L"ep_taskbar."},
    {ipc::kConflictExplorerPatcher, L"ExplorerPatcher", ModuleMatchKind::PrefixAndDllSuffix, L"ExplorerPatcher."},
    {ipc::kConflictWindhawk, L"Windhawk", ModuleMatchKind::PrefixAndDllSuffix, L"windhawk"},
    {ipc::kConflictWindhawk, L"Windhawk", ModuleMatchKind::PathContains, L"\\windhawk\\"},
}};

// 集中维护的进程冲突规则表。
constexpr std::array<ProcessConflictRule, 5U> kProcessConflictRules = {{
    {ipc::kConflictTranslucentTB, L"TranslucentTB", L"TranslucentTB.exe"},
    {ipc::kConflictWindhawk, L"Windhawk", L"windhawk.exe"},
    {ipc::kConflictStartAllBack, L"StartAllBack", L"StartAllBackCfg.exe"},
    {ipc::kConflictRoundedTB, L"RoundedTB", L"RoundedTB.exe"},
    {ipc::kConflictTaskbarX, L"TaskbarX", L"TaskbarX.exe"},
}};

std::wstring_view ExtractFileName(std::wstring_view path) noexcept
{
    const size_t sepPos = path.find_last_of(L"\\/");
    if (sepPos == std::wstring_view::npos)
    {
        return path;
    }
    return path.substr(sepPos + 1U);
}

std::wstring_view ExtractDirectory(std::wstring_view path) noexcept
{
    const size_t sepPos = path.find_last_of(L"\\/");
    if (sepPos == std::wstring_view::npos)
    {
        return {};
    }
    return path.substr(0U, sepPos);
}

std::wstring NormalizePath(std::wstring_view path)
{
    std::wstring normalized(path);
    std::replace(normalized.begin(), normalized.end(), L'/', L'\\');
    if (normalized.starts_with(L"\\\\?\\"))
    {
        normalized.erase(0U, 4U);
    }
    while (normalized.size() > 3U && normalized.back() == L'\\')
    {
        normalized.pop_back();
    }
    if (normalized.size() == 3U && normalized[1] == L':' && normalized[2] == L'\\')
    {
        normalized.pop_back();
    }
    return normalized;
}

bool IsTrustedWindowsSystemDirectory(std::wstring_view dirPath, std::wstring_view normalizedWindowsDir)
{
    if (dirPath.empty() || normalizedWindowsDir.empty())
    {
        return false;
    }

    const std::wstring normDir = NormalizePath(dirPath);
    const std::wstring system32 = std::wstring(normalizedWindowsDir) + L"\\System32";
    if (gp::base::core::EqualsIgnoreCase(normDir, system32))
    {
        return true;
    }

    const std::wstring sysWow64 = std::wstring(normalizedWindowsDir) + L"\\SysWOW64";
    if (gp::base::core::EqualsIgnoreCase(normDir, sysWow64))
    {
        return true;
    }

    const std::wstring winSxS = std::wstring(normalizedWindowsDir) + L"\\WinSxS";
    if (gp::base::core::EqualsIgnoreCase(normDir, winSxS))
    {
        return true;
    }

    const std::wstring winSxSPrefix = winSxS + L"\\";
    return gp::base::core::StartsWithIgnoreCase(normDir, winSxSPrefix);
}

bool MatchModuleRule(const ModuleConflictRule& rule, std::wstring_view modulePath,
                     std::wstring_view normalizedWindowsDir)
{
    const std::wstring_view fileName = ExtractFileName(modulePath);
    if (fileName.empty())
    {
        return false;
    }

    if (rule.matchKind == ModuleMatchKind::ExactFileName)
    {
        return gp::base::core::EqualsIgnoreCase(fileName, rule.pattern);
    }

    if (rule.matchKind == ModuleMatchKind::PrefixAndDllSuffix)
    {
        return gp::base::core::StartsWithIgnoreCase(fileName, rule.pattern) &&
               gp::base::core::EndsWithIgnoreCase(fileName, L".dll");
    }

    if (rule.matchKind == ModuleMatchKind::PathContains)
    {
        const std::wstring normalized = NormalizePath(modulePath);
        const std::wstring lowered = gp::base::core::ToLower(normalized);
        return lowered.find(rule.pattern) != std::wstring::npos;
    }

    if (rule.matchKind == ModuleMatchKind::NonSystemWindowsDll)
    {
        if (!gp::base::core::EqualsIgnoreCase(fileName, rule.pattern))
        {
            return false;
        }
        const std::wstring_view dirPath = ExtractDirectory(modulePath);
        if (dirPath.empty())
        {
            return false;
        }
        return !IsTrustedWindowsSystemDirectory(dirPath, normalizedWindowsDir);
    }

    return false;
}

void RecordConflict(ConflictScanResult& result, uint32_t flag, std::wstring_view displayName,
                    std::wstring_view evidence)
{
    if (flag == ipc::kConflictNone || (result.flags & flag) != 0U)
    {
        return;
    }
    result.flags |= flag;
    result.conflicts.push_back(DetectedConflict{flag, std::wstring(displayName), std::wstring(evidence)});
}

std::wstring QueryWindowsDirectory()
{
    const UINT required = ::GetWindowsDirectoryW(nullptr, 0U);
    if (required == 0U)
    {
        return L"C:\\Windows";
    }

    std::wstring dir(required, L'\0');
    const UINT written = ::GetWindowsDirectoryW(dir.data(), required);
    if (written == 0U || written >= required)
    {
        return L"C:\\Windows";
    }
    dir.resize(written);
    return dir;
}

std::vector<std::wstring> EnumerateExplorerModules(DWORD explorerPid)
{
    if (explorerPid == 0U)
    {
        return {};
    }

    wil::unique_handle process(::OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, explorerPid));
    if (!process)
    {
        GP_LOG_WARN("host", "conflict scan cannot open explorer pid={} for module inspection: lastError={}",
                    explorerPid, ::GetLastError());
        return {};
    }

    // 复用现有句柄记录 Shell 创建时间，重启后也能与同一宿主的 HostEntry 对齐。
    FILETIME created{}, exited{}, kernel{}, user{};
    if (::GetProcessTimes(process.get(), &created, &exited, &kernel, &user))
    {
        const auto ticks = (static_cast<ULONGLONG>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
        GP_LOG_INFO("boot", "host={} pid={} event=ExplorerCreated createdUtc100ns={}", ::GetCurrentProcessId(),
                    explorerPid, ticks);
    }

    std::vector<HMODULE> modules(256U);
    DWORD bytesNeeded = 0U;
    bool enumerated = false;
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        const DWORD bufferBytes = static_cast<DWORD>(modules.size() * sizeof(HMODULE));
        const BOOL ok =
            ::EnumProcessModulesEx(process.get(), modules.data(), bufferBytes, &bytesNeeded, LIST_MODULES_ALL);
        if (ok == FALSE)
        {
            GP_LOG_WARN("host", "EnumProcessModulesEx failed for explorer pid={}: lastError={}", explorerPid,
                        ::GetLastError());
            return {};
        }

        const size_t moduleCount = static_cast<size_t>(bytesNeeded) / sizeof(HMODULE);
        if (moduleCount <= modules.size())
        {
            modules.resize(moduleCount);
            enumerated = true;
            break;
        }
        modules.resize(moduleCount + 32U);
    }

    if (!enumerated)
    {
        return {};
    }

    std::vector<std::wstring> paths;
    paths.reserve(modules.size());
    std::wstring pathBuffer(512U, L'\0');

    for (const HMODULE mod : modules)
    {
        while (true)
        {
            const DWORD copied =
                ::GetModuleFileNameExW(process.get(), mod, pathBuffer.data(), static_cast<DWORD>(pathBuffer.size()));
            if (copied == 0U)
            {
                break;
            }
            if (copied < pathBuffer.size() - 1U)
            {
                paths.emplace_back(pathBuffer.data(), copied);
                break;
            }
            if (pathBuffer.size() >= 32768U)
            {
                paths.emplace_back(pathBuffer.data(), copied);
                break;
            }
            pathBuffer.resize(pathBuffer.size() * 2U);
        }
    }

    return paths;
}

std::vector<std::wstring> EnumerateRunningProcesses()
{
    const HANDLE rawSnapshot = ::CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0U);
    if (rawSnapshot == INVALID_HANDLE_VALUE)
    {
        GP_LOG_WARN("host", "CreateToolhelp32Snapshot failed during conflict scan: lastError={}", ::GetLastError());
        return {};
    }
    wil::unique_handle snapshot(rawSnapshot);

    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    if (::Process32FirstW(snapshot.get(), &entry) == FALSE)
    {
        return {};
    }

    std::vector<std::wstring> processNames;
    do
    {
        if (entry.szExeFile[0] != L'\0')
        {
            processNames.emplace_back(entry.szExeFile);
        }
    } while (::Process32NextW(snapshot.get(), &entry) != FALSE);

    return processNames;
}

} // namespace

ConflictScanResult EvaluateConflicts(std::span<const std::wstring_view> explorerModules,
                                     std::span<const std::wstring_view> runningProcesses,
                                     std::wstring_view windowsDirectory) noexcept
{
    try
    {
        ConflictScanResult result;
        const std::wstring normalizedWindowsDir = NormalizePath(windowsDirectory);

        for (const std::wstring_view modulePath : explorerModules)
        {
            if (modulePath.empty())
            {
                continue;
            }
            for (const auto& rule : kModuleConflictRules)
            {
                if (MatchModuleRule(rule, modulePath, normalizedWindowsDir))
                {
                    RecordConflict(result, rule.flag, rule.displayName, modulePath);
                    break;
                }
            }
        }

        for (const std::wstring_view processEntry : runningProcesses)
        {
            const std::wstring_view processName = ExtractFileName(processEntry);
            if (processName.empty())
            {
                continue;
            }
            for (const auto& rule : kProcessConflictRules)
            {
                if (gp::base::core::EqualsIgnoreCase(processName, rule.processName))
                {
                    RecordConflict(result, rule.flag, rule.displayName, processName);
                    break;
                }
            }
        }

        return result;
    }
    catch (...)
    {
        return {};
    }
}

ConflictScanResult DetectLiveConflicts(DWORD explorerPid) noexcept
{
    try
    {
        const std::wstring windowsDir = QueryWindowsDirectory();
        const std::vector<std::wstring> moduleStorage = EnumerateExplorerModules(explorerPid);
        const std::vector<std::wstring> processStorage = EnumerateRunningProcesses();

        std::vector<std::wstring_view> moduleViews;
        moduleViews.reserve(moduleStorage.size());
        for (const auto& path : moduleStorage)
        {
            moduleViews.emplace_back(path);
        }

        std::vector<std::wstring_view> processViews;
        processViews.reserve(processStorage.size());
        for (const auto& name : processStorage)
        {
            processViews.emplace_back(name);
        }

        return EvaluateConflicts(moduleViews, processViews, windowsDir);
    }
    catch (...)
    {
        return {};
    }
}

std::wstring FormatConflictWarningMessage(std::span<const DetectedConflict> conflicts) noexcept
{
    try
    {
        if (conflicts.empty())
        {
            return {};
        }

        std::wstring names;
        for (size_t i = 0U; i < conflicts.size(); ++i)
        {
            if (conflicts[i].displayName.empty())
            {
                continue;
            }
            if (!names.empty())
            {
                names.append(base::i18n::DefaultLocale() == base::i18n::Locale::ZhCN ? L"、" : L", ");
            }
            names.append(conflicts[i].displayName);
        }

        if (names.empty())
        {
            return {};
        }

        return FormatHostText("host.warning.conflict_body", L"{software}", names);
    }
    catch (...)
    {
        return {};
    }
}

} // namespace gp::apps::host
