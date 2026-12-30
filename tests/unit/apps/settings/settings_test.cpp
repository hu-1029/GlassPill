#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/core/error.h>
#include <gp/base/core/strings.h>
#include <gp/base/i18n/i18n.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/ipc/shared_memory.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/contracts/settings/general.h>
#include <gp/ui/framework/controls/settings_expander.h>
#include <gp/ui/framework/i18n.h>
#include <gp/ui/framework/metrics.h>
#include <gp/version.h>

#include "about/about_page.h"
#include "about/update_panel.h"
#include "app_context.h"
#include "cli.h"
#include "diagnostics/diagnostics_page.h"
#include "general/general_page.h"
#include "page_registry.h"
#include "settings_shell.h"
#include "shared_state_reader.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

namespace
{

using gp::apps::settings::AppContext;
using gp::apps::settings::ClearSafeModeFlags;
using gp::apps::settings::CreateDefaultPages;
using gp::apps::settings::DecodeConflictNames;
using gp::apps::settings::DiagnosticsPage;
using gp::apps::settings::EvaluateSafeModeStatus;
using gp::apps::settings::FormatConflictSummary;
using gp::apps::settings::FormatDiagnosticsReport;
using gp::apps::settings::FormatEngineStatus;
using gp::apps::settings::FormatLoadPath;
using gp::apps::settings::FormatSystemVersion;
using gp::apps::settings::FormatVersionQuad;
using gp::apps::settings::GeneralPage;
using gp::apps::settings::kConsecutiveFailuresSetting;
using gp::apps::settings::ParseSettingsCommandLine;
using gp::apps::settings::RunElevatedHostRegister;
using gp::apps::settings::SafeModeStatus;
using gp::apps::settings::SettingsShell;
using gp::apps::settings::SharedStateReader;
using gp::apps::settings::SharedStateSnapshot;
using gp::base::config::ConfigStore;
using gp::base::config::CreateMemoryBackend;
using gp::contracts::ipc::EngineStatus;
using gp::contracts::ipc::FeatureStatus;
using gp::contracts::ipc::kConflictExplorerPatcher;
using gp::contracts::ipc::kConflictStartAllBack;
using gp::contracts::ipc::kConflictTranslucentTB;
using gp::contracts::ipc::kLoadPathInjected;
using gp::contracts::ipc::kLoadPathShellServiceObject;
using gp::contracts::ipc::kSharedStateMagic;
using gp::contracts::ipc::kSharedStateVersion;
using gp::contracts::ipc::SafeModeReason;
using gp::contracts::ipc::SharedStateV1;
using gp::contracts::settings::general::kForceSafeMode;
using gp::ui::framework::I18n;
using gp::ui::framework::LanguagePreference;
using gp::ui::framework::Locale;
using gp::ui::framework::Tr;

std::wstring UniqueObjectName(std::wstring_view suffix)
{
    static std::atomic<uint32_t> counter{0U};
    const uint32_t seq = ++counter;
    return L"Local\\GlassPill.SettingsTest." + std::to_wstring(::GetCurrentProcessId()) + L"." + std::to_wstring(seq) +
           L"." + std::wstring(suffix);
}

TEST(SettingsAppTest, ParsesSelfTestCommandLine)
{
    const wchar_t* normalArgv[] = {L"GlassPillSettings.exe"};
    EXPECT_FALSE(ParseSettingsCommandLine(1, normalArgv).selfTest);

    const wchar_t* dashArgv[] = {L"GlassPillSettings.exe", L"--selftest"};
    EXPECT_TRUE(ParseSettingsCommandLine(2, dashArgv).selfTest);

    const wchar_t* slashArgv[] = {L"GlassPillSettings.exe", L"/SELFTEST"};
    EXPECT_TRUE(ParseSettingsCommandLine(2, slashArgv).selfTest);

    const wchar_t* mixedArgv[] = {L"GlassPillSettings.exe", L"--unknown", L"--SelfTest"};
    EXPECT_TRUE(ParseSettingsCommandLine(3, mixedArgv).selfTest);
}

TEST(SettingsAppTest, PageRegistryOrderAndSelfTestLayoutSucceed)
{
    ASSERT_EQ(I18n::Global().LoadFromResources(nullptr, LanguagePreference::ZhCN), S_OK);

    ConfigStore store(CreateMemoryBackend());
    AppContext context;
    context.configStore = &store;
    context.interactive = false;
    context.sharedStateName = UniqueObjectName(L"AbsentState");
    context.statusEventName = UniqueObjectName(L"AbsentEvent");

    auto pages = CreateDefaultPages(context);
    ASSERT_EQ(pages.size(), 4U);
    EXPECT_EQ(pages[0]->Title(), Tr("settings.nav.general"));
    EXPECT_EQ(pages[1]->Title(), Tr("settings.nav.taskbar"));
    EXPECT_EQ(pages[2]->Title(), Tr("settings.nav.diagnostics"));
    EXPECT_EQ(pages[3]->Title(), Tr("settings.nav.about"));

    SettingsShell shell(std::move(pages));
    EXPECT_EQ(shell.PageCount(), 4U);
    EXPECT_EQ(shell.ActiveIndex(), 0U);

    shell.RunSelfTestLayout();
}

TEST(SettingsAppTest, AppearanceTokensReflowExistingPagesInBothLanguages)
{
    using namespace gp::ui::framework::metrics;
    ConfigStore store(CreateMemoryBackend());
    AppContext context;
    context.configStore = &store;
    context.interactive = false;
    context.sharedStateName = UniqueObjectName(L"AbsentState");
    context.statusEventName = UniqueObjectName(L"AbsentEvent");
    for (const auto language : {LanguagePreference::ZhCN, LanguagePreference::EnUS})
    {
        ASSERT_EQ(I18n::Global().LoadFromResources(nullptr, language), S_OK);
        SettingsShell shell(CreateDefaultPages(context));
        ASSERT_EQ(shell.PageCount(), 4U);
        ASSERT_EQ(shell.Children().size(), 2U);
        for (size_t i = 0; i < shell.PageCount(); ++i)
        {
            shell.ActivatePage(i);
            for (const float width : {1360.f, 1040.f, 800.f, 1360.f})
            {
                const TextScaleScope scale(width == 800 ? 2.25f : 1.f);
                (void)shell.Measure({width, kPageHeight});
                shell.Arrange({0, 0, width, kPageHeight});
                EXPECT_EQ(shell.ActiveIndex(), i);
                const auto nav = shell.Children()[0]->Bounds();
                const auto body = shell.Children()[1]->Bounds();
                EXPECT_LE(nav.x + nav.width, body.x);
                EXPECT_FLOAT_EQ(body.x, Page(width).rail + Page(width).margin);
                EXPECT_FLOAT_EQ(body.width, Page(width).content);
                EXPECT_NEAR(width - body.x - body.width, Page(width).margin, 0.001f);
            }
        }
    }
}

TEST(SettingsAppTest, UpdateViewsWorkOfflineInBothLanguages)
{
    ConfigStore store(CreateMemoryBackend());
    AppContext context;
    context.configStore = &store;
    context.interactive = false;
    for (const auto language : {LanguagePreference::ZhCN, LanguagePreference::EnUS})
    {
        ASSERT_EQ(I18n::Global().LoadFromResources(nullptr, language), S_OK);
        EXPECT_TRUE(gp::apps::settings::SelfTestUpdatePanel(context));
    }
}

TEST(SettingsAppTest, AboutExpandsBothCompleteLicenseResources)
{
    ConfigStore store(CreateMemoryBackend());
    AppContext context;
    context.configStore = &store;
    context.interactive = false;
    for (const auto language : {LanguagePreference::ZhCN, LanguagePreference::EnUS})
    {
        ASSERT_EQ(I18n::Global().LoadFromResources(nullptr, language), S_OK);
        gp::apps::settings::AboutPage page(context);
        gp::ui::framework::StackPanel root;
        page.BuildContent(root);
        size_t count = 0;
        for (const auto& child : root.Children())
        {
            auto* card = dynamic_cast<gp::ui::framework::SettingsExpander*>(child.get());
            if (!card)
                continue;
            const auto bytes =
                gp::base::i18n::LoadEmbeddedResource(nullptr, count == 0 ? L"GP_LICENSE" : L"GP_NOTICES");
            ASSERT_TRUE(bytes.Ok());
            ASSERT_EQ(card->Children().size(), 1U);
            card->SetExpanded(true);
            const auto& body = *card->Children().front();
            EXPECT_TRUE(body.Visible());
            EXPECT_EQ(body.AccessibleName(), gp::base::core::Utf8ToWide(bytes.Value()));
            EXPECT_GT(card->Measure({420, 100000}).height, 1000);
            ++count;
        }
        EXPECT_EQ(count, 2U);
    }
}

void ExpectStatusCard(const gp::ui::framework::Element& root, std::wstring_view title, std::wstring_view expected)
{
    const auto children = root.Children();
    for (size_t i = 1U; i < children.size(); ++i)
    {
        const auto* card = dynamic_cast<const gp::ui::framework::SettingsCard*>(children[i].get());
        if (card && card->AccessibleName() == title)
        {
            const auto* bar = dynamic_cast<const gp::ui::framework::InfoBar*>(children[i - 1U].get());
            ASSERT_NE(bar, nullptr);
            EXPECT_EQ(bar->AccessibleName(), expected);
            EXPECT_EQ(card->Description(), expected);
            return;
        }
    }
    FAIL() << "Missing status card: " << std::wstring(title);
}

TEST(SettingsAppTest, GeneralCardsFollowRegistrationAndSafeModeMessages)
{
    ASSERT_EQ(I18n::Global().LoadFromResources(nullptr, LanguagePreference::ZhCN), S_OK);
    ConfigStore store(CreateMemoryBackend());
    AppContext context;
    context.configStore = &store;
    context.interactive = false;
    context.sharedStateName = UniqueObjectName(L"General");

    using gp::services::registration::RegistrationStatus;
    RegistrationStatus status;
    status.comRegistered = true;
    status.ssoRegistered = true;
    bool queryFailed = false;
    gp::ui::framework::StackPanel root;
    GeneralPage page(context, [&]() -> gp::Result<RegistrationStatus> {
        if (queryFailed)
        {
            return gp::Fail(E_ACCESSDENIED);
        }
        return status;
    });
    page.BuildContent(root);
    const auto registration = Tr("settings.general.early_load.title");
    const auto safeMode = Tr("settings.general.safe_mode.title");
    page.OnShown();
    ExpectStatusCard(root, registration, Tr("settings.general.early_load.missing"));
    ExpectStatusCard(root, safeMode, Tr("settings.general.safe_mode.inactive"));

    status.pathMatches = true;
    ASSERT_EQ(store.Set(kForceSafeMode, true), S_OK);
    page.OnShown();
    ExpectStatusCard(root, registration, Tr("settings.general.early_load.registered"));
    ExpectStatusCard(root, safeMode,
                     Tr("settings.general.safe_mode.active") + L" " + Tr("settings.general.safe_mode.reason_prefix") +
                         Tr("host.warning.safe_mode_user_forced"));

    queryFailed = true;
    ASSERT_EQ(ClearSafeModeFlags(store), S_OK);
    page.OnShown();
    ExpectStatusCard(root, registration, Tr("settings.general.early_load.query_failed"));
    ExpectStatusCard(root, safeMode, Tr("settings.general.safe_mode.inactive"));
}

TEST(SettingsAppTest, EvaluatesAndClearsSafeModeAndBumpsRevision)
{
    ConfigStore store(CreateMemoryBackend());
    SharedStateSnapshot emptySnapshot;

    SafeModeStatus status = EvaluateSafeModeStatus(store, emptySnapshot);
    EXPECT_FALSE(status.active);
    EXPECT_EQ(status.reason, SafeModeReason::None);

    // 1. ForceSafeMode -> UserForced
    ASSERT_EQ(store.Set(kForceSafeMode, true), S_OK);
    status = EvaluateSafeModeStatus(store, emptySnapshot);
    EXPECT_TRUE(status.active);
    EXPECT_EQ(status.reason, SafeModeReason::UserForced);

    // 2. 连续失败 >= 3 -> CrashLoop
    ASSERT_EQ(store.Set(kConsecutiveFailuresSetting, 3U), S_OK);
    status = EvaluateSafeModeStatus(store, emptySnapshot);
    EXPECT_TRUE(status.active);
    EXPECT_EQ(status.reason, SafeModeReason::CrashLoop);

    // 3. 共享状态上报 ShiftKey 优先显示引擎原因
    SharedStateSnapshot engineSafe;
    engineSafe.available = true;
    engineSafe.engine.status = EngineStatus::SafeMode;
    engineSafe.engine.safeModeReason = SafeModeReason::ShiftKey;
    status = EvaluateSafeModeStatus(store, engineSafe);
    EXPECT_TRUE(status.active);
    EXPECT_EQ(status.reason, SafeModeReason::ShiftKey);

    // 4. 退出安全模式清零崩溃计数、关闭 ForceSafeMode 并递增 Revision
    const uint32_t revBefore = store.Revision();
    ASSERT_EQ(ClearSafeModeFlags(store), S_OK);
    EXPECT_EQ(store.Get(kConsecutiveFailuresSetting), 0U);
    EXPECT_FALSE(store.Get(kForceSafeMode));
    EXPECT_EQ(store.Revision(), revBefore + 1U);
    EXPECT_EQ(store.Get(gp::contracts::settings::general::kSafeModeExitRequest), 1U);

    // 校验缺失路径不拉起 UAC
    EXPECT_EQ(RunElevatedHostRegister(L"", nullptr).Error(), E_INVALIDARG);
    EXPECT_EQ(RunElevatedHostRegister(L"C:\\NonExistent\\GlassPill.exe", nullptr).Error(),
              HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
}

TEST(SettingsAppTest, SharedStateReaderOpensReadOnlyAndFormatsDiagnostics)
{
    ASSERT_EQ(I18n::Global().LoadFromResources(nullptr, LanguagePreference::EnUS), S_OK);

    const std::wstring stateName = UniqueObjectName(L"SharedState");
    const std::wstring eventName = UniqueObjectName(L"StatusEvent");

    // 映射尚未存在时只读打开应返回 unavailable，且不创建映射
    SharedStateReader reader;
    EXPECT_FALSE(reader.ReadSnapshot(stateName).available);
    EXPECT_FALSE(reader.IsOpen());

    auto sectionRes =
        gp::base::ipc::SharedSection<SharedStateV1>::CreateOrOpen(stateName, kSharedStateMagic, kSharedStateVersion);
    ASSERT_TRUE(sectionRes.Ok());
    auto& state = *sectionRes.Value().Get();

    state.host.commandSeq = 2U;
    state.host.conflictFlags = kConflictStartAllBack | kConflictTranslucentTB;

    state.engine.statusSeq = 4U;
    state.engine.enginePid = 4321U;
    state.engine.engineVersion[0] = 0U;
    state.engine.engineVersion[1] = 1U;
    state.engine.engineVersion[2] = 0U;
    state.engine.engineVersion[3] = 42U;
    state.engine.status = EngineStatus::Degraded;
    state.engine.loadPath = kLoadPathInjected;
    state.engine.lastError = E_ACCESSDENIED;
    strcpy_s(state.engine.lastErrorSource, "taskbar_transparency");
    state.engine.featureCount = 2U;
    strcpy_s(state.engine.features[0].id, "taskbar_transparency");
    state.engine.features[0].status = FeatureStatus::Running;
    state.engine.features[0].lastError = S_OK;
    strcpy_s(state.engine.features[1].id, "context_menu");
    state.engine.features[1].status = FeatureStatus::Faulted;
    state.engine.features[1].lastError = E_FAIL;

    const SharedStateSnapshot snap = reader.ReadSnapshot(stateName);
    ASSERT_TRUE(snap.available);
    EXPECT_EQ(snap.engine.enginePid, 4321U);
    EXPECT_EQ(snap.engine.status, EngineStatus::Degraded);
    EXPECT_EQ(snap.engine.loadPath, kLoadPathInjected);
    EXPECT_EQ(snap.engine.featureCount, 2U);
    EXPECT_EQ(snap.host.conflictFlags, kConflictStartAllBack | kConflictTranslucentTB);

    EXPECT_EQ(FormatVersionQuad(snap.engine.engineVersion), L"0.1.0.42");
    EXPECT_EQ(FormatLoadPath(kLoadPathShellServiceObject, true), Tr("settings.diagnostics.load_path.sso"));
    EXPECT_EQ(FormatLoadPath(kLoadPathInjected, true), Tr("settings.diagnostics.load_path.injected"));
    EXPECT_EQ(FormatEngineStatus(EngineStatus::Running), Tr("settings.diagnostics.status.running"));

    const auto conflicts = DecodeConflictNames(kConflictStartAllBack | kConflictExplorerPatcher);
    ASSERT_EQ(conflicts.size(), 2U);
    EXPECT_EQ(conflicts[0], L"StartAllBack");
    EXPECT_EQ(conflicts[1], L"ExplorerPatcher");
    EXPECT_EQ(FormatConflictSummary(0U), Tr("settings.diagnostics.conflicts_none"));

    gp::base::os::OsInfo fakeOs;
    fakeOs.build = 22631U;
    fakeOs.ubr = 3880U;
    fakeOs.displayVersion = L"23H2";
    fakeOs.editionId = L"Professional";
    fakeOs.nativeMachine = IMAGE_FILE_MACHINE_AMD64;
    EXPECT_NE(FormatSystemVersion(fakeOs).find(L"Windows 11 23H2 (Build 22631.3880, x64, Professional)"),
              std::wstring::npos);

    const std::wstring report = FormatDiagnosticsReport(snap, &fakeOs);
    EXPECT_NE(report.find(L"0.1.0.42"), std::wstring::npos);
    EXPECT_NE(report.find(L"taskbar_transparency"), std::wstring::npos);
    EXPECT_NE(report.find(L"context_menu"), std::wstring::npos);
    EXPECT_NE(report.find(L"0x80070005"), std::wstring::npos);
    EXPECT_NE(report.find(L"StartAllBack, TranslucentTB"), std::wstring::npos);

    // 验证 DiagnosticsPage 后台订阅 kEngineStatusEvent 后通过 PostMessage 回到 UI 线程刷新
    auto statusEv = gp::base::ipc::NamedEvent::Create(eventName);
    ASSERT_TRUE(statusEv.Ok());

    ConfigStore store(CreateMemoryBackend());
    AppContext context;
    context.configStore = &store;
    context.sharedStateName = stateName;
    context.statusEventName = eventName;
    context.interactive = true;

    gp::ui::framework::StackPanel root;
    DiagnosticsPage page(context);
    page.BuildContent(root);
    page.OnShown();

    state.engine.status = EngineStatus::Running;
    state.engine.statusSeq = 6U;
    ASSERT_EQ(statusEv.Value().Set(), S_OK);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    const std::wstring expectedRunning = L"Engine Status    : " + Tr("settings.diagnostics.status.running");
    while (std::chrono::steady_clock::now() < deadline && page.LastReport().find(expectedRunning) == std::wstring::npos)
    {
        MSG msg{};
        while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE) != FALSE)
        {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    EXPECT_NE(page.LastReport().find(expectedRunning), std::wstring::npos);
    page.OnHidden();
}

} // namespace
