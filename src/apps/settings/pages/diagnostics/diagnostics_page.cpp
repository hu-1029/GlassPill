#include "diagnostics_page.h"

#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/base/os/os_info.h>
#include <gp/base/os/paths.h>
#include <gp/contracts/ids/ids.h>
#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/controls/settings_card.h>
#include <gp/ui/framework/i18n.h>
#include <gp/ui/framework/metrics.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <format>
#include <shellapi.h>
#include <shlobj.h>
#include <string>
#include <utility>

namespace gp::apps::settings
{

namespace
{

namespace ipc = contracts::ipc;
using ui::framework::Button;
using ui::framework::ButtonStyle;
using ui::framework::Element;
using ui::framework::InfoBar;
using ui::framework::Orientation;
using ui::framework::SettingsCard;
using ui::framework::Severity;
using ui::framework::StackPanel;
using ui::framework::TextBlock;
using ui::framework::TextLevel;
using ui::framework::Tr;
using namespace ui::framework::metrics;

constexpr UINT kMsgRefreshDiagnostics = WM_APP + 0x10U;
constexpr wchar_t kNotifyWindowClass[] = L"GlassPill.Settings.DiagnosticsNotify";

[[nodiscard]] Severity SeverityForEngineStatus(bool available, ipc::EngineStatus status) noexcept
{
    if (!available || status == ipc::EngineStatus::NotLoaded || status == ipc::EngineStatus::Stopping)
    {
        return Severity::Info;
    }
    if (status == ipc::EngineStatus::Running || status == ipc::EngineStatus::Starting)
    {
        return Severity::Success;
    }
    if (status == ipc::EngineStatus::Degraded || status == ipc::EngineStatus::SafeMode)
    {
        return Severity::Warning;
    }
    return Severity::Error;
}

} // namespace

HRESULT CopyTextToClipboard(HWND ownerHwnd, std::wstring_view text) noexcept
{
    if (::OpenClipboard(ownerHwnd) == FALSE)
    {
        return base::core::HResultFromLastError();
    }
    GP_SCOPE_EXIT
    {
        (void)::CloseClipboard();
    };

    if (::EmptyClipboard() == FALSE)
    {
        return base::core::HResultFromLastError();
    }

    const size_t byteCount = (text.size() + 1U) * sizeof(wchar_t);
    HGLOBAL mem = ::GlobalAlloc(GMEM_MOVEABLE, byteCount);
    if (mem == nullptr)
    {
        return E_OUTOFMEMORY;
    }

    void* locked = ::GlobalLock(mem);
    if (locked == nullptr)
    {
        ::GlobalFree(mem);
        return base::core::HResultFromLastError();
    }

    if (!text.empty())
    {
        std::memcpy(locked, text.data(), text.size() * sizeof(wchar_t));
    }
    static_cast<wchar_t*>(locked)[text.size()] = L'\0';
    (void)::GlobalUnlock(mem);

    if (::SetClipboardData(CF_UNICODETEXT, mem) == nullptr)
    {
        ::GlobalFree(mem);
        return base::core::HResultFromLastError();
    }
    return S_OK;
}

HRESULT OpenLogsDirectory(HWND ownerHwnd) noexcept
{
    const auto localAppData = base::os::GetKnownFolder(FOLDERID_LocalAppData);
    if (localAppData.Failed())
    {
        return localAppData.Error();
    }

    const std::wstring logsDir =
        base::os::JoinPath(localAppData.Value(), contracts::ids::kAppDataFolder, contracts::ids::kLogsFolder);
    std::error_code ec;
    (void)std::filesystem::create_directories(std::filesystem::path(logsDir), ec);

    const HINSTANCE execRes = ::ShellExecuteW(ownerHwnd, L"open", logsDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(execRes) <= 32)
    {
        return E_FAIL;
    }
    return S_OK;
}

DiagnosticsPage::DiagnosticsPage(AppContext& context) noexcept : m_context(context) {}

DiagnosticsPage::~DiagnosticsPage()
{
    StopStatusSubscription();
}

std::wstring DiagnosticsPage::Title() const
{
    return Tr("settings.nav.diagnostics");
}

std::wstring DiagnosticsPage::Icon() const
{
    return L"\uE9D9";
}

void DiagnosticsPage::BuildContent(Element& root)
{
    AddChildElement<TextBlock>(root, Tr("settings.diagnostics.title"), TextLevel::Title);

    auto& actions = AddChildElement<StackPanel>(root, Orientation::Adaptive, kGap);
    auto& openLogsBtn = AddChildElement<Button>(actions, Tr("settings.common.open_logs"));
    openLogsBtn.onClick = [this] { HandleOpenLogs(); };
    auto& copyBtn = AddChildElement<Button>(actions, Tr("settings.diagnostics.copy_info"));
    copyBtn.onClick = [this] { HandleCopyDiagnostics(); };
    auto& exportBtn = AddChildElement<Button>(root, Tr("host.tray.export_diagnostics"), ButtonStyle::Accent);
    exportBtn.onClick = [this] {
        if (!m_context.interactive)
            return;
        const auto dir = base::os::GetModuleDirectory(nullptr);
        const auto owner = m_context.ownerWindow ? m_context.ownerWindow() : nullptr;
        const auto host = dir ? base::os::JoinPath(dir.Value(), contracts::ids::kHostExeName) : std::wstring{};
        if (host.empty() || reinterpret_cast<INT_PTR>(::ShellExecuteW(
                                owner, L"open", host.c_str(), L"/export-diagnostics", nullptr, SW_SHOWNORMAL)) <= 32)
        {
            m_actionFeedback->SetMessage(Severity::Error, Tr("host.dialog.export_failed"));
            m_actionFeedback->SetVisible(true);
        }
    };

    m_actionFeedback = &AddChildElement<InfoBar>(root, Severity::Info, L"");
    m_actionFeedback->SetVisible(false);

    m_statusBanner =
        &AddChildElement<InfoBar>(root, Severity::Info, Tr("settings.diagnostics.shared_state_unavailable"));

    AddChildElement<TextBlock>(root, Tr("settings.diagnostics.subtitle_runtime"), TextLevel::Subtitle);
    auto& statusCard = AddChildElement<SettingsCard>(root, L"\uE9D9", Tr("settings.diagnostics.engine_status"));
    m_engineStatusText = &AddChildElement<TextBlock>(statusCard, L"-", TextLevel::Body, true, false);

    auto& loadPathCard = AddChildElement<SettingsCard>(root, L"\uE8B7", Tr("settings.diagnostics.load_path"));
    m_loadPathText = &AddChildElement<TextBlock>(loadPathCard, L"-", TextLevel::Body, true, false);

    auto& versionCard = AddChildElement<SettingsCard>(root, L"\uE946", Tr("settings.diagnostics.version"));
    m_engineVersionText = &AddChildElement<TextBlock>(versionCard, L"-", TextLevel::Body, true, false);

    auto& lastErrorCard = AddChildElement<SettingsCard>(root, L"\uEA39", Tr("settings.diagnostics.last_error"));
    m_lastErrorText = &AddChildElement<TextBlock>(lastErrorCard, L"-", TextLevel::Body, true, false);

    AddChildElement<TextBlock>(root, Tr("settings.diagnostics.subtitle_features"), TextLevel::Subtitle);
    m_featuresList = &AddChildElement<StackPanel>(root, Orientation::Vertical, kGap);

    AddChildElement<TextBlock>(root, Tr("settings.diagnostics.subtitle_environment"), TextLevel::Subtitle);
    auto& conflictsCard = AddChildElement<SettingsCard>(root, L"\uE7BA", Tr("settings.diagnostics.conflicts"));
    m_conflictsText = &AddChildElement<TextBlock>(conflictsCard, L"-", TextLevel::Body, true, false);

    auto& sysVerCard = AddChildElement<SettingsCard>(root, L"\uE770", Tr("settings.diagnostics.system_version"));
    m_systemVersionText = &AddChildElement<TextBlock>(sysVerCard, L"-", TextLevel::Body, true, false);

    Refresh();
}

void DiagnosticsPage::OnShown()
{
    Refresh();
    if (m_context.interactive)
    {
        StartStatusSubscription();
    }
}

void DiagnosticsPage::OnHidden()
{
    StopStatusSubscription();
}

void DiagnosticsPage::Refresh() noexcept
{
    try
    {
        const SharedStateSnapshot snapshot = m_reader.ReadSnapshot(m_context.sharedStateName);
        const auto osInfoRes = base::os::QueryOsInfo();
        const base::os::OsInfo* osInfoPtr = osInfoRes.Ok() ? &osInfoRes.Value() : nullptr;

        const bool engineLoaded = snapshot.available && snapshot.engine.enginePid != 0U;

        if (m_statusBanner != nullptr)
        {
            const Severity severity = SeverityForEngineStatus(snapshot.available, snapshot.engine.status);
            std::wstring bannerMsg = Tr("settings.diagnostics.shared_state_unavailable");
            if (snapshot.available)
            {
                bannerMsg = FormatEngineStatus(snapshot.engine.status);
            }
            m_statusBanner->SetMessage(severity, std::move(bannerMsg));
        }

        if (m_engineStatusText != nullptr)
        {
            m_engineStatusText->SetText(FormatEngineStatus(snapshot.engine.status));
        }

        if (m_loadPathText != nullptr)
        {
            m_loadPathText->SetText(FormatLoadPath(snapshot.engine.loadPath, engineLoaded));
        }

        if (m_engineVersionText != nullptr)
        {
            m_engineVersionText->SetText(FormatVersionQuad(snapshot.engine.engineVersion));
        }

        if (m_lastErrorText != nullptr)
        {
            if (snapshot.available && FAILED(snapshot.engine.lastError))
            {
                std::wstring errText = base::core::FormatHResult(snapshot.engine.lastError);
                const std::wstring source = base::core::Utf8ToWide(snapshot.engine.lastErrorSource);
                if (!source.empty())
                {
                    errText.append(L" (");
                    errText.append(source);
                    errText.push_back(L')');
                }
                m_lastErrorText->SetText(std::move(errText));
            }
            else
            {
                m_lastErrorText->SetText(L"S_OK");
            }
        }

        if (m_featuresList != nullptr)
        {
            m_featuresList->ClearChildren();
            const uint32_t maxSlots = static_cast<uint32_t>(ipc::kMaxFeatureSlots);
            const uint32_t count = snapshot.available ? std::min(snapshot.engine.featureCount, maxSlots) : 0U;
            if (count == 0U)
            {
                AddChildElement<TextBlock>(*m_featuresList, Tr("settings.diagnostics.features_empty"),
                                           TextLevel::Caption);
            }
            else
            {
                for (uint32_t i = 0U; i < count; ++i)
                {
                    const auto& slot = snapshot.engine.features[i];
                    const std::wstring id = base::core::Utf8ToWide(slot.id);
                    const std::wstring desc = std::format(L"{}  |  {}", FormatFeatureStatus(slot.status),
                                                          base::core::FormatHResult(slot.lastError));
                    AddChildElement<SettingsCard>(*m_featuresList, L"\uE74C", id.empty() ? L"<unnamed>" : id, desc);
                }
            }
        }

        if (m_conflictsText != nullptr)
        {
            m_conflictsText->SetText(FormatConflictSummary(snapshot.host.conflictFlags));
        }

        if (m_systemVersionText != nullptr)
        {
            m_systemVersionText->SetText(osInfoPtr != nullptr ? FormatSystemVersion(*osInfoPtr) : L"-");
        }

        m_lastReport = FormatDiagnosticsReport(snapshot, osInfoPtr);
    }
    catch (...)
    {
    }
}

void DiagnosticsPage::StartStatusSubscription() noexcept
{
    if (m_watcherThread.joinable())
    {
        return;
    }

    try
    {
        WNDCLASSW wc{};
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpfnWndProc = &DiagnosticsPage::NotifyWndProc;
        wc.lpszClassName = kNotifyWindowClass;
        if (::RegisterClassW(&wc) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        {
            return;
        }

        m_notifyHwnd =
            ::CreateWindowExW(0U, kNotifyWindowClass, L"", 0U, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, this);
        if (m_notifyHwnd == nullptr)
        {
            return;
        }

        m_stopEvent.create(wil::EventOptions::ManualReset);
        auto statusEv = base::ipc::NamedEvent::Create(m_context.statusEventName);
        if (statusEv.Failed())
        {
            ::DestroyWindow(m_notifyHwnd);
            m_notifyHwnd = nullptr;
            m_stopEvent.reset();
            return;
        }
        m_statusEvent = std::move(statusEv).Value();

        const HWND targetHwnd = m_notifyHwnd;
        const HANDLE stopHandle = m_stopEvent.get();
        const HANDLE statusHandle = m_statusEvent.Get();

        m_watcherThread = std::thread([targetHwnd, stopHandle, statusHandle]() noexcept {
            const std::array<HANDLE, 2U> handles = {stopHandle, statusHandle};
            for (;;)
            {
                const DWORD wait =
                    ::WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, INFINITE);
                if (wait == WAIT_OBJECT_0 + 1U)
                {
                    (void)::PostMessageW(targetHwnd, kMsgRefreshDiagnostics, 0U, 0L);
                    continue;
                }
                break;
            }
        });
    }
    catch (...)
    {
        StopStatusSubscription();
    }
}

void DiagnosticsPage::StopStatusSubscription() noexcept
{
    if (m_stopEvent)
    {
        m_stopEvent.SetEvent();
    }
    if (m_watcherThread.joinable())
    {
        m_watcherThread.join();
    }
    m_statusEvent.Close();
    m_stopEvent.reset();
    if (m_notifyHwnd != nullptr)
    {
        ::DestroyWindow(m_notifyHwnd);
        m_notifyHwnd = nullptr;
    }
}

void DiagnosticsPage::HandleOpenLogs() noexcept
{
    if (!m_context.interactive)
    {
        return;
    }
    const HWND owner = m_context.ownerWindow ? m_context.ownerWindow() : nullptr;
    if (FAILED(OpenLogsDirectory(owner)) && m_actionFeedback != nullptr)
    {
        m_actionFeedback->SetMessage(Severity::Error, Tr("settings.diagnostics.open_logs_failed"));
        m_actionFeedback->SetVisible(true);
    }
}

void DiagnosticsPage::HandleCopyDiagnostics() noexcept
{
    Refresh();
    if (!m_context.interactive)
    {
        return;
    }
    const HWND owner = m_context.ownerWindow ? m_context.ownerWindow() : nullptr;
    const HRESULT hr = CopyTextToClipboard(owner, m_lastReport);
    if (m_actionFeedback != nullptr)
    {
        if (SUCCEEDED(hr))
        {
            m_actionFeedback->SetMessage(Severity::Success, Tr("settings.diagnostics.copied_notice"));
        }
        else
        {
            m_actionFeedback->SetMessage(Severity::Error, Tr("settings.diagnostics.copy_failed"));
        }
        m_actionFeedback->SetVisible(true);
    }
}

LRESULT CALLBACK DiagnosticsPage::NotifyWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) noexcept
{
    auto* self = reinterpret_cast<DiagnosticsPage*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE)
    {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = static_cast<DiagnosticsPage*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }

    if (self != nullptr && message == kMsgRefreshDiagnostics)
    {
        self->Refresh();
        return 0;
    }

    if (message == WM_NCDESTROY)
    {
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    }
    return ::DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace gp::apps::settings
