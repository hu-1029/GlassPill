#include <gp/base/core/scope.h>
#include <gp/base/i18n/i18n.h>
#include <gp/contracts/ipc/shared_state.h>

#include "conflict_detector.h"
#include "host_text.h"

#include <gtest/gtest.h>

#include <array>
#include <string_view>

namespace
{

using gp::apps::host::ConflictScanResult;
using gp::apps::host::DetectedConflict;
using gp::apps::host::DetectLiveConflicts;
using gp::apps::host::EvaluateConflicts;
using gp::apps::host::FormatConflictWarningMessage;
using gp::contracts::ipc::kConflictExplorerPatcher;
using gp::contracts::ipc::kConflictNone;
using gp::contracts::ipc::kConflictRoundedTB;
using gp::contracts::ipc::kConflictStartAllBack;
using gp::contracts::ipc::kConflictTaskbarX;
using gp::contracts::ipc::kConflictTranslucentTB;
using gp::contracts::ipc::kConflictWindhawk;

TEST(ConflictDetectorTest, IgnoresCleanSystemModulesAndProcesses)
{
    const std::array<std::wstring_view, 5U> modules = {
        L"C:\\Windows\\explorer.exe",
        L"C:\\Windows\\System32\\dxgi.dll",
        L"C:\\Windows\\SysWOW64\\dxgi.dll",
        L"\\\\?\\C:\\Windows\\System32\\DXGI.DLL",
        L"C:\\Windows\\WinSxS\\amd64_microsoft-windows-dxgi_31bf3856ad364e35\\dxgi.dll",
    };
    const std::array<std::wstring_view, 3U> processes = {
        L"explorer.exe",
        L"svchost.exe",
        L"GlassPill.exe",
    };

    const ConflictScanResult result = EvaluateConflicts(modules, processes, L"C:\\Windows");
    EXPECT_EQ(result.flags, kConflictNone);
    EXPECT_TRUE(result.conflicts.empty());
    EXPECT_TRUE(FormatConflictWarningMessage(result.conflicts).empty());
}

TEST(ConflictDetectorTest, DetectsStartAllBackModulesAndConfigProcess)
{
    {
        const std::array<std::wstring_view, 1U> modules = {L"C:\\Program Files\\StartAllBack\\StartAllBackX64.dll"};
        const ConflictScanResult result = EvaluateConflicts(modules, {}, L"C:\\Windows");
        EXPECT_EQ(result.flags, kConflictStartAllBack);
        ASSERT_EQ(result.conflicts.size(), 1U);
        EXPECT_EQ(result.conflicts[0].displayName, L"StartAllBack");
    }

    {
        const std::array<std::wstring_view, 1U> modules = {L"C:\\Program Files\\StartAllBack\\startallbacka64.dll"};
        const ConflictScanResult result = EvaluateConflicts(modules, {}, L"C:\\Windows");
        EXPECT_EQ(result.flags, kConflictStartAllBack);
        ASSERT_EQ(result.conflicts.size(), 1U);
        EXPECT_EQ(result.conflicts[0].displayName, L"StartAllBack");
    }

    {
        const std::array<std::wstring_view, 1U> processes = {L"StartAllBackCfg.exe"};
        const ConflictScanResult result = EvaluateConflicts({}, processes, L"C:\\Windows");
        EXPECT_EQ(result.flags, kConflictStartAllBack);
        ASSERT_EQ(result.conflicts.size(), 1U);
        EXPECT_EQ(result.conflicts[0].displayName, L"StartAllBack");
    }
}

TEST(ConflictDetectorTest, DetectsExplorerPatcherProxyDxgiAndTaskbarDlls)
{
    {
        const std::array<std::wstring_view, 1U> modules = {L"C:\\Program Files\\ExplorerPatcher\\dxgi.dll"};
        const ConflictScanResult result = EvaluateConflicts(modules, {}, L"C:\\Windows");
        EXPECT_EQ(result.flags, kConflictExplorerPatcher);
        ASSERT_EQ(result.conflicts.size(), 1U);
        EXPECT_EQ(result.conflicts[0].displayName, L"ExplorerPatcher");
    }

    {
        // ExplorerPatcher 典型代理位置：直接位于 C:\Windows\dxgi.dll（非 System32/SysWOW64/WinSxS）
        const std::array<std::wstring_view, 1U> modules = {L"C:\\Windows\\dxgi.dll"};
        const ConflictScanResult result = EvaluateConflicts(modules, {}, L"C:\\Windows\\");
        EXPECT_EQ(result.flags, kConflictExplorerPatcher);
    }

    {
        const std::array<std::wstring_view, 1U> modules = {L"C:\\Program Files\\ExplorerPatcher\\ep_taskbar.5.dll"};
        const ConflictScanResult result = EvaluateConflicts(modules, {}, L"C:\\Windows");
        EXPECT_EQ(result.flags, kConflictExplorerPatcher);
    }

    {
        const std::array<std::wstring_view, 1U> modules = {
            L"C:\\Program Files\\ExplorerPatcher\\ExplorerPatcher.amd64.dll"};
        const ConflictScanResult result = EvaluateConflicts(modules, {}, L"C:\\Windows");
        EXPECT_EQ(result.flags, kConflictExplorerPatcher);
    }
}

TEST(ConflictDetectorTest, DetectsWindhawkModulesAndProcesses)
{
    {
        const std::array<std::wstring_view, 1U> modules = {L"C:\\ProgramData\\Windhawk\\Engine\\1.5\\windhawk.dll"};
        const ConflictScanResult result = EvaluateConflicts(modules, {}, L"C:\\Windows");
        EXPECT_EQ(result.flags, kConflictWindhawk);
        ASSERT_EQ(result.conflicts.size(), 1U);
        EXPECT_EQ(result.conflicts[0].displayName, L"Windhawk");
    }

    {
        // Windhawk 注入的独立 Mod DLL 即使不以 windhawk 开头，路径仍位于 \Windhawk\ 目录下
        const std::array<std::wstring_view, 1U> modules = {
            L"C:\\ProgramData\\Windhawk\\Engine\\Mods\\windows-11-taskbar-styler.dll"};
        const ConflictScanResult result = EvaluateConflicts(modules, {}, L"C:\\Windows");
        EXPECT_EQ(result.flags, kConflictWindhawk);
    }

    {
        const std::array<std::wstring_view, 1U> processes = {L"WINDHAWK.EXE"};
        const ConflictScanResult result = EvaluateConflicts({}, processes, L"C:\\Windows");
        EXPECT_EQ(result.flags, kConflictWindhawk);
    }
}

TEST(ConflictDetectorTest, DetectsTaskbarTweakerProcessesAndDeduplicatesAcrossSources)
{
    const std::array<std::wstring_view, 3U> modules = {
        L"C:\\Program Files\\StartAllBack\\StartAllBackX64.dll",
        L"C:\\ProgramData\\Windhawk\\Engine\\windhawk.dll",
        L"C:\\Windows\\System32\\dxgi.dll",
    };
    const std::array<std::wstring_view, 5U> processes = {
        L"TranslucentTB.exe", L"windhawk.exe", L"StartAllBackCfg.exe", L"C:\\Tools\\RoundedTB.exe", L"TaskbarX.exe",
    };

    const ConflictScanResult result = EvaluateConflicts(modules, processes, L"C:\\Windows");
    const uint32_t expectedFlags =
        kConflictStartAllBack | kConflictWindhawk | kConflictTranslucentTB | kConflictRoundedTB | kConflictTaskbarX;
    EXPECT_EQ(result.flags, expectedFlags);
    ASSERT_EQ(result.conflicts.size(), 5U);
}

TEST(ConflictDetectorTest, FormatsLocalizedWarningMessageForSingleAndMultipleConflicts)
{
    namespace i18n = gp::base::i18n;
    GP_SCOPE_EXIT
    {
        i18n::ResetDefaultTable();
    };
    ASSERT_TRUE(i18n::InitializeDefaultTable().Ok());
    i18n::SetDefaultLocale(i18n::Locale::ZhCN);
    const std::array<DetectedConflict, 1U> single = {
        DetectedConflict{kConflictTranslucentTB, L"TranslucentTB", L"TranslucentTB.exe"},
    };
    EXPECT_EQ(FormatConflictWarningMessage(single), L"检测到 TranslucentTB，可能与 GlassPill 的任务栏效果冲突");

    const std::array<DetectedConflict, 2U> multiple = {
        DetectedConflict{kConflictStartAllBack, L"StartAllBack", L"StartAllBackX64.dll"},
        DetectedConflict{kConflictTranslucentTB, L"TranslucentTB", L"TranslucentTB.exe"},
    };
    EXPECT_EQ(FormatConflictWarningMessage(multiple),
              L"检测到 StartAllBack、TranslucentTB，可能与 GlassPill 的任务栏效果冲突");

    i18n::SetDefaultLocale(i18n::Locale::EnUS);
    EXPECT_EQ(FormatConflictWarningMessage(single),
              L"Detected TranslucentTB, which may conflict with GlassPill taskbar effects");
    EXPECT_EQ(FormatConflictWarningMessage(multiple),
              L"Detected StartAllBack, TranslucentTB, which may conflict with GlassPill taskbar effects");
}

TEST(HostTextTest, SubstitutesVersionAndFeatureInBothLanguages)
{
    namespace i18n = gp::base::i18n;
    using gp::apps::host::FormatHostText;
    GP_SCOPE_EXIT
    {
        i18n::ResetDefaultTable();
    };
    ASSERT_TRUE(i18n::InitializeDefaultTable().Ok());
    for (auto locale : {i18n::Locale::ZhCN, i18n::Locale::EnUS})
    {
        i18n::SetDefaultLocale(locale);
        const auto about = FormatHostText("host.dialog.about_body", L"{version}", L"1.2.3");
        EXPECT_NE(about.find(L"1.2.3"), std::wstring::npos);
        EXPECT_NE(about.find(L"GlassPill.exe"), std::wstring::npos);
        EXPECT_EQ(about.find(L"{version}"), std::wstring::npos);
        const auto fault = FormatHostText("host.warning.feature_faulted_body", L"{feature}", L"taskbar_transparency");
        EXPECT_NE(fault.find(L"taskbar_transparency"), std::wstring::npos);
        EXPECT_EQ(fault.find(L"{feature}"), std::wstring::npos);
    }
}

TEST(ConflictDetectorTest, LiveScanWithZeroExplorerPidDoesNotCrash)
{
    const ConflictScanResult result = DetectLiveConflicts(0U);
    if (result.flags == kConflictNone)
    {
        EXPECT_TRUE(result.conflicts.empty());
    }
    else
    {
        EXPECT_FALSE(result.conflicts.empty());
    }
}

} // namespace
