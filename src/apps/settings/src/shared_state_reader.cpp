#include "shared_state_reader.h"

#include <gp/base/core/error.h>
#include <gp/base/core/strings.h>
#include <gp/contracts/ipc/protocol.h>
#include <gp/ui/framework/i18n.h>
#include <gp/version.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>

namespace gp::apps::settings
{

namespace
{

namespace ipc = contracts::ipc;
using ui::framework::Tr;

[[nodiscard]] uint64_t ReadSeqAcquire(const uint64_t& value) noexcept
{
    return static_cast<uint64_t>(ReadAcquire64(reinterpret_cast<const volatile LONG64*>(&value)));
}

[[nodiscard]] uint64_t ReadSeqRelaxed(const uint64_t& value) noexcept
{
    return static_cast<uint64_t>(ReadNoFence64(reinterpret_cast<const volatile LONG64*>(&value)));
}

[[nodiscard]] uint32_t ReadU32Relaxed(const uint32_t& value) noexcept
{
    return static_cast<uint32_t>(ReadNoFence(reinterpret_cast<const volatile LONG*>(&value)));
}

[[nodiscard]] HRESULT ReadHrRelaxed(const HRESULT& value) noexcept
{
    return static_cast<HRESULT>(ReadNoFence(reinterpret_cast<const volatile LONG*>(&value)));
}

template <class EnumT> [[nodiscard]] EnumT ReadEnum32Relaxed(const EnumT& value) noexcept
{
    static_assert(sizeof(EnumT) == sizeof(uint32_t));
    return static_cast<EnumT>(ReadNoFence(reinterpret_cast<const volatile LONG*>(&value)));
}

template <size_t N> void ReadU32Array(uint32_t (&dst)[N], const uint32_t (&src)[N]) noexcept
{
    for (size_t i = 0U; i < N; ++i)
    {
        dst[i] = ReadU32Relaxed(src[i]);
    }
}

template <size_t N> void ReadCharArray(char (&dst)[N], const char (&src)[N]) noexcept
{
    for (size_t i = 0U; i < N; ++i)
    {
        dst[i] = static_cast<char>(ReadNoFence8(reinterpret_cast<const volatile CHAR*>(&src[i])));
    }
    dst[N - 1U] = '\0';
}

[[nodiscard]] std::wstring FormatMachineArch(USHORT nativeMachine)
{
    switch (nativeMachine)
    {
    case IMAGE_FILE_MACHINE_AMD64:
        return L"x64";
    case IMAGE_FILE_MACHINE_ARM64:
        return L"ARM64";
    case IMAGE_FILE_MACHINE_I386:
        return L"x86";
    default:
        return L"Unknown";
    }
}

[[nodiscard]] bool HasNonZeroVersion(const uint32_t (&version)[4]) noexcept
{
    return version[0] != 0U || version[1] != 0U || version[2] != 0U || version[3] != 0U;
}

} // namespace

bool SharedStateReader::TryOpen(std::wstring_view sharedStateName) noexcept
{
    Close();
    if (sharedStateName.empty())
    {
        return false;
    }

    try
    {
        const std::wstring name(sharedStateName);
        wil::unique_handle mapping(::OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str()));
        if (!mapping)
        {
            return false;
        }

        wil::unique_mapview_ptr<const void> view(
            ::MapViewOfFile(mapping.get(), FILE_MAP_READ, 0U, 0U, sizeof(ipc::SharedStateV1)));
        if (!view)
        {
            return false;
        }

        MEMORY_BASIC_INFORMATION mbi{};
        if (::VirtualQuery(view.get(), &mbi, sizeof(mbi)) == 0U || mbi.RegionSize < sizeof(ipc::SharedStateV1))
        {
            return false;
        }

        const auto* header = static_cast<const base::ipc::SharedHeader*>(view.get());
        const uint32_t size = static_cast<uint32_t>(ReadAcquire(reinterpret_cast<const volatile LONG*>(&header->size)));
        const uint32_t magic = ReadU32Relaxed(header->magic);
        const uint32_t version = ReadU32Relaxed(header->version);
        const bool validHeader = (magic == ipc::kSharedStateMagic) && (version == ipc::kSharedStateVersion) &&
                                 (size == sizeof(ipc::SharedStateV1));
        if (!validHeader)
        {
            return false;
        }

        m_mapping = std::move(mapping);
        m_view = std::move(view);
        return true;
    }
    catch (...)
    {
        return false;
    }
}

void SharedStateReader::Close() noexcept
{
    m_view.reset();
    m_mapping.reset();
}

bool SharedStateReader::ReadEngineLocked(ipc::EngineSection& out) const noexcept
{
    if (!m_view)
    {
        return false;
    }

    const auto& in = static_cast<const ipc::SharedStateV1*>(m_view.get())->engine;
    for (uint32_t attempt = 0U; attempt < ipc::kSeqLockMaxReadRetries; ++attempt)
    {
        const uint64_t before = ReadSeqAcquire(in.statusSeq);
        if (!ipc::IsSeqWriteInProgress(before))
        {
            ipc::EngineSection copy{};
            copy.statusSeq = before;
            copy.enginePid = ReadU32Relaxed(in.enginePid);
            ReadU32Array(copy.engineVersion, in.engineVersion);
            copy.status = ReadEnum32Relaxed(in.status);
            copy.safeModeReason = ReadEnum32Relaxed(in.safeModeReason);
            copy.loadPath = ReadU32Relaxed(in.loadPath);
            copy.commandAckSeq = ReadSeqRelaxed(in.commandAckSeq);
            copy.lastError = ReadHrRelaxed(in.lastError);
            ReadCharArray(copy.lastErrorSource, in.lastErrorSource);
            copy.featureCount = std::min(ReadU32Relaxed(in.featureCount), static_cast<uint32_t>(ipc::kMaxFeatureSlots));
            for (size_t i = 0U; i < copy.featureCount; ++i)
            {
                ReadCharArray(copy.features[i].id, in.features[i].id);
                copy.features[i].status = ReadEnum32Relaxed(in.features[i].status);
                copy.features[i].lastError = ReadHrRelaxed(in.features[i].lastError);
            }
            std::atomic_thread_fence(std::memory_order_acquire);
            const uint64_t after = ReadSeqRelaxed(in.statusSeq);
            if (ipc::IsSeqSnapshotConsistent(before, after))
            {
                out = copy;
                return true;
            }
        }
        YieldProcessor();
    }
    return false;
}

bool SharedStateReader::ReadHostLocked(ipc::HostSection& out) const noexcept
{
    if (!m_view)
    {
        return false;
    }

    const auto& in = static_cast<const ipc::SharedStateV1*>(m_view.get())->host;
    for (uint32_t attempt = 0U; attempt < ipc::kSeqLockMaxReadRetries; ++attempt)
    {
        const uint64_t before = ReadSeqAcquire(in.commandSeq);
        if (!ipc::IsSeqWriteInProgress(before))
        {
            ipc::HostSection copy{};
            copy.commandSeq = before;
            copy.hostPid = ReadU32Relaxed(in.hostPid);
            ReadU32Array(copy.hostVersion, in.hostVersion);
            copy.command = ReadEnum32Relaxed(in.command);
            copy.conflictFlags = ReadU32Relaxed(in.conflictFlags);
            std::atomic_thread_fence(std::memory_order_acquire);
            const uint64_t after = ReadSeqRelaxed(in.commandSeq);
            if (ipc::IsSeqSnapshotConsistent(before, after))
            {
                out = copy;
                return true;
            }
        }
        YieldProcessor();
    }
    return false;
}

SharedStateSnapshot SharedStateReader::ReadSnapshot(std::wstring_view sharedStateName) noexcept
{
    SharedStateSnapshot snapshot;
    if (!IsOpen() && !TryOpen(sharedStateName))
    {
        return snapshot;
    }

    const bool engineOk = ReadEngineLocked(snapshot.engine);
    const bool hostOk = ReadHostLocked(snapshot.host);
    snapshot.available = engineOk || hostOk;
    return snapshot;
}

std::wstring FormatEngineStatus(ipc::EngineStatus status)
{
    switch (status)
    {
    case ipc::EngineStatus::NotLoaded:
        return Tr("settings.diagnostics.status.not_loaded");
    case ipc::EngineStatus::Starting:
        return Tr("settings.diagnostics.status.starting");
    case ipc::EngineStatus::Running:
        return Tr("settings.diagnostics.status.running");
    case ipc::EngineStatus::Degraded:
        return Tr("settings.diagnostics.status.degraded");
    case ipc::EngineStatus::SafeMode:
        return Tr("settings.diagnostics.status.safe_mode");
    case ipc::EngineStatus::Stopping:
        return Tr("settings.diagnostics.status.stopping");
    case ipc::EngineStatus::Faulted:
        return Tr("settings.diagnostics.status.faulted");
    default:
        return Tr("settings.diagnostics.status.unknown");
    }
}

std::wstring FormatSafeModeReason(ipc::SafeModeReason reason)
{
    switch (reason)
    {
    case ipc::SafeModeReason::CrashLoop:
        return Tr("host.warning.safe_mode_crash_loop");
    case ipc::SafeModeReason::ShiftKey:
        return Tr("host.warning.safe_mode_shift_key");
    case ipc::SafeModeReason::UserForced:
        return Tr("host.warning.safe_mode_user_forced");
    case ipc::SafeModeReason::HostCommanded:
        return Tr("host.warning.safe_mode_host_commanded");
    case ipc::SafeModeReason::UnsupportedBuild:
        return Tr("host.warning.safe_mode_unsupported_build");
    case ipc::SafeModeReason::None:
    default:
        return Tr("host.warning.safe_mode_unknown");
    }
}

std::wstring FormatLoadPath(uint32_t loadPath, bool engineLoaded)
{
    if (!engineLoaded)
    {
        return Tr("settings.diagnostics.load_path.none");
    }
    if (loadPath == ipc::kLoadPathShellServiceObject)
    {
        return Tr("settings.diagnostics.load_path.sso");
    }
    if (loadPath == ipc::kLoadPathInjected)
    {
        return Tr("settings.diagnostics.load_path.injected");
    }
    return Tr("settings.diagnostics.status.unknown");
}

std::wstring FormatFeatureStatus(ipc::FeatureStatus status)
{
    switch (status)
    {
    case ipc::FeatureStatus::Disabled:
        return Tr("settings.diagnostics.feature_status.disabled");
    case ipc::FeatureStatus::Unsupported:
        return Tr("settings.diagnostics.feature_status.unsupported");
    case ipc::FeatureStatus::Starting:
        return Tr("settings.diagnostics.feature_status.starting");
    case ipc::FeatureStatus::Running:
        return Tr("settings.diagnostics.feature_status.running");
    case ipc::FeatureStatus::Faulted:
        return Tr("settings.diagnostics.feature_status.faulted");
    case ipc::FeatureStatus::Conflicted:
        return Tr("settings.diagnostics.feature_status.conflicted");
    case ipc::FeatureStatus::Degraded:
        return Tr("settings.diagnostics.feature_status.degraded");
    default:
        return Tr("settings.diagnostics.status.unknown");
    }
}

std::wstring FormatVersionQuad(const uint32_t (&version)[4])
{
    if (!HasNonZeroVersion(version))
    {
        return L"-";
    }
    return std::format(L"{}.{}.{}.{}", version[0], version[1], version[2], version[3]);
}

std::vector<std::wstring> DecodeConflictNames(uint32_t conflictFlags)
{
    std::vector<std::wstring> names;
    if ((conflictFlags & ipc::kConflictStartAllBack) != 0U)
    {
        names.emplace_back(L"StartAllBack");
    }
    if ((conflictFlags & ipc::kConflictExplorerPatcher) != 0U)
    {
        names.emplace_back(L"ExplorerPatcher");
    }
    if ((conflictFlags & ipc::kConflictWindhawk) != 0U)
    {
        names.emplace_back(L"Windhawk");
    }
    if ((conflictFlags & ipc::kConflictTranslucentTB) != 0U)
    {
        names.emplace_back(L"TranslucentTB");
    }
    if ((conflictFlags & ipc::kConflictRoundedTB) != 0U)
    {
        names.emplace_back(L"RoundedTB");
    }
    if ((conflictFlags & ipc::kConflictTaskbarX) != 0U)
    {
        names.emplace_back(L"TaskbarX");
    }
    return names;
}

std::wstring FormatConflictSummary(uint32_t conflictFlags)
{
    const auto names = DecodeConflictNames(conflictFlags);
    if (names.empty())
    {
        return Tr("settings.diagnostics.conflicts_none");
    }

    std::wstring joined;
    for (size_t i = 0U; i < names.size(); ++i)
    {
        if (i > 0U)
        {
            joined.append(L", ");
        }
        joined.append(names[i]);
    }
    return joined;
}

std::wstring FormatSystemVersion(const base::os::OsInfo& info)
{
    const std::wstring_view family = (info.build >= 22000U) ? L"Windows 11" : L"Windows 10";
    std::wstring text(family);
    if (!info.displayVersion.empty())
    {
        text.append(L" ");
        text.append(info.displayVersion);
    }
    text.append(std::format(L" (Build {}.{}, {}", info.build, info.ubr, FormatMachineArch(info.nativeMachine)));
    if (!info.editionId.empty())
    {
        text.append(L", ");
        text.append(info.editionId);
    }
    text.push_back(L')');
    return text;
}

std::wstring FormatDiagnosticsReport(const SharedStateSnapshot& snapshot, const base::os::OsInfo* osInfo)
{
    const bool engineLoaded = snapshot.available && snapshot.engine.enginePid != 0U;
    std::wstring report;
    report.append(L"GlassPill Diagnostics\r\n");
    report.append(L"=====================\r\n");
    const std::wstring commit = base::core::Utf8ToWide(GP_GIT_COMMIT);
    report.append(std::format(L"Settings Version : {} ({})\r\n", GP_VERSION_WSTRING, commit));
    if (osInfo != nullptr)
    {
        report.append(std::format(L"System Version   : {}\r\n", FormatSystemVersion(*osInfo)));
    }
    report.append(std::format(L"Shared State     : {}\r\n", snapshot.available ? L"Available" : L"Unavailable"));
    report.append(std::format(L"Engine Status    : {}\r\n", FormatEngineStatus(snapshot.engine.status)));
    report.append(std::format(L"Load Path        : {}\r\n", FormatLoadPath(snapshot.engine.loadPath, engineLoaded)));
    report.append(std::format(L"Engine Version   : {}\r\n", FormatVersionQuad(snapshot.engine.engineVersion)));
    if (snapshot.engine.enginePid != 0U)
    {
        report.append(std::format(L"Engine PID       : {}\r\n", snapshot.engine.enginePid));
    }
    if (snapshot.engine.status == ipc::EngineStatus::SafeMode)
    {
        report.append(std::format(L"Safe Mode Reason : {}\r\n", FormatSafeModeReason(snapshot.engine.safeModeReason)));
    }
    if (FAILED(snapshot.engine.lastError))
    {
        const std::wstring source = base::core::Utf8ToWide(snapshot.engine.lastErrorSource);
        report.append(std::format(L"Last Error       : {}{}\r\n", base::core::FormatHResult(snapshot.engine.lastError),
                                  source.empty() ? L"" : (L" [" + source + L"]")));
    }

    report.append(std::format(L"Conflicts        : {}\r\n", FormatConflictSummary(snapshot.host.conflictFlags)));

    report.append(L"Features:\r\n");
    const uint32_t count = std::min(snapshot.engine.featureCount, static_cast<uint32_t>(ipc::kMaxFeatureSlots));
    if (!snapshot.available || count == 0U)
    {
        report.append(L"  (none)\r\n");
    }
    else
    {
        for (uint32_t i = 0U; i < count; ++i)
        {
            const auto& slot = snapshot.engine.features[i];
            const std::wstring id = base::core::Utf8ToWide(slot.id);
            report.append(std::format(L"  - {} : {} ({})\r\n", id.empty() ? L"<unnamed>" : id,
                                      FormatFeatureStatus(slot.status), base::core::FormatHResult(slot.lastError)));
        }
    }

    return report;
}

} // namespace gp::apps::settings
