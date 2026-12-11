#include <gp/base/os/os_info.h>
#include <gp/base/os/registry.h>

#include <array>

namespace gp::base::os
{

namespace
{

struct BuildMapping
{
    uint32_t minBuild;
    uint32_t maxBuild;
    WindowsRelease release;
};

// 集中维护的 Windows Build 号与发布版本映射表
constexpr std::array<BuildMapping, 6> kBuildMappings = {{
    {19041U, 19045U, WindowsRelease::Win10},
    {22000U, 22000U, WindowsRelease::Win11_21H2},
    {22621U, 22621U, WindowsRelease::Win11_22H2},
    {22631U, 22631U, WindowsRelease::Win11_23H2},
    {26100U, 26100U, WindowsRelease::Win11_24H2},
    {26200U, 26200U, WindowsRelease::Win11_25H2},
}};

constexpr uint32_t kLatestKnownWin11Build = 26200U;

USHORT QueryNativeMachine() noexcept
{
    using IsWow64Process2Fn = BOOL(WINAPI*)(HANDLE, USHORT*, USHORT*);
    if (const HMODULE kernel32 = ::GetModuleHandleW(L"kernel32.dll"); kernel32 != nullptr)
    {
        const auto fn = reinterpret_cast<IsWow64Process2Fn>(::GetProcAddress(kernel32, "IsWow64Process2"));
        if (fn != nullptr)
        {
            USHORT processMachine = IMAGE_FILE_MACHINE_UNKNOWN;
            USHORT nativeMachine = IMAGE_FILE_MACHINE_UNKNOWN;
            if (fn(::GetCurrentProcess(), &processMachine, &nativeMachine) != FALSE)
            {
                return nativeMachine;
            }
        }
    }

    SYSTEM_INFO sysInfo = {};
    ::GetNativeSystemInfo(&sysInfo);
    switch (sysInfo.wProcessorArchitecture)
    {
    case PROCESSOR_ARCHITECTURE_AMD64:
        return IMAGE_FILE_MACHINE_AMD64;
    case PROCESSOR_ARCHITECTURE_ARM64:
        return IMAGE_FILE_MACHINE_ARM64;
    case PROCESSOR_ARCHITECTURE_INTEL:
        return IMAGE_FILE_MACHINE_I386;
    default:
        return IMAGE_FILE_MACHINE_UNKNOWN;
    }
}

} // namespace

gp::Result<OsInfo> QueryOsInfo() noexcept
{
    using RtlGetVersionFn = NTSTATUS(NTAPI*)(PRTL_OSVERSIONINFOW);

    const HMODULE ntdll = ::GetModuleHandleW(L"ntdll.dll");
    if (ntdll == nullptr)
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND));
    }

    const auto rtlGetVersion = reinterpret_cast<RtlGetVersionFn>(::GetProcAddress(ntdll, "RtlGetVersion"));
    if (rtlGetVersion == nullptr)
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
    }

    RTL_OSVERSIONINFOEXW versionInfo = {};
    versionInfo.dwOSVersionInfoSize = sizeof(versionInfo);
    const NTSTATUS status = rtlGetVersion(reinterpret_cast<PRTL_OSVERSIONINFOW>(&versionInfo));
    if (!NT_SUCCESS(status))
    {
        return gp::Fail(HRESULT_FROM_NT(status));
    }

    try
    {
        OsInfo info;
        info.major = versionInfo.dwMajorVersion;
        info.minor = versionInfo.dwMinorVersion;
        info.build = versionInfo.dwBuildNumber;
        info.isServer = (versionInfo.wProductType != VER_NT_WORKSTATION);
        info.nativeMachine = QueryNativeMachine();

        constexpr std::wstring_view kCurrentVersionPath = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
        if (auto keyRes = RegKey::Open(HKEY_LOCAL_MACHINE, kCurrentVersionPath, KEY_READ, RegView::Force64);
            keyRes.Ok())
        {
            const RegKey& key = keyRes.Value();
            if (auto ubr = key.ReadDword(L"UBR"); ubr.Ok())
            {
                info.ubr = ubr.Value();
            }
            if (auto disp = key.ReadString(L"DisplayVersion"); disp.Ok())
            {
                info.displayVersion = std::move(disp).Value();
            }
            else if (auto relId = key.ReadString(L"ReleaseId"); relId.Ok())
            {
                info.displayVersion = std::move(relId).Value();
            }
            if (auto edition = key.ReadString(L"EditionID"); edition.Ok())
            {
                info.editionId = std::move(edition).Value();
            }
        }

        return gp::Ok(std::move(info));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

WindowsRelease ClassifyBuild(uint32_t build) noexcept
{
    for (const auto& entry : kBuildMappings)
    {
        if (build >= entry.minBuild && build <= entry.maxBuild)
        {
            return entry.release;
        }
    }
    if (build > kLatestKnownWin11Build)
    {
        return WindowsRelease::Win11_Future;
    }
    return WindowsRelease::Unknown;
}

bool MeetsMinimumBuild(const OsInfo& info, uint32_t minBuild) noexcept
{
    return info.build >= minBuild;
}

} // namespace gp::base::os
