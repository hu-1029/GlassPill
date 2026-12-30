#include "update_panel.h"

#include <gp/base/core/strings.h>
#include <gp/contracts/settings/general.h>
#include <gp/services/updater/client.h>
#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/controls/settings_card.h>
#include <gp/ui/framework/controls/text_block.h>
#include <gp/ui/framework/controls/toggle_switch.h>
#include <gp/ui/framework/i18n.h>
#include <gp/ui/framework/metrics.h>

#include <atomic>
#include <commctrl.h>
#include <format>
#include <thread>

namespace gp::apps::settings
{
namespace
{
using namespace ui::framework;
using namespace ui::framework::metrics;
namespace updater = services::updater;
namespace general = contracts::settings::general;

enum class Phase
{
    Idle,
    Hint,
    Checking,
    Current,
    Available,
    Downloading,
    Ready,
    Installing,
    Started,
    CheckFailed,
    InstallFailed
};

// 只有明确选择立即安装才返回 true。Esc、关闭、确认框创建失败均保留已下载文件。
constexpr UINT kAskInstall = WM_APP + 0x31U;
constexpr int kInstallNow = 101;
constexpr int kLater = 102;

template <typename ShowDialog> bool ConfirmInstall(HWND owner, ShowDialog show)
{
    const auto title = Tr("settings.update.title");
    const auto question = Tr("settings.update.question");
    const auto detail = Tr("settings.update.defer");
    const auto now = Tr("settings.update.install");
    const auto later = Tr("settings.update.later");
    const TASKDIALOG_BUTTON buttons[] = {{kInstallNow, now.c_str()}, {kLater, later.c_str()}};
    TASKDIALOGCONFIG dialog{};
    dialog.cbSize = sizeof(dialog);
    dialog.hwndParent = owner;
    dialog.dwFlags = static_cast<TASKDIALOG_FLAGS>(TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW);
    dialog.pszWindowTitle = title.c_str();
    dialog.pszMainInstruction = question.c_str();
    dialog.pszContent = detail.c_str();
    dialog.pButtons = buttons;
    dialog.cButtons = 2;
    dialog.nDefaultButton = kLater;
    int choice = 0;
    return SUCCEEDED(show(&dialog, &choice)) && choice == kInstallNow;
}

class ProgressBar final : public Element
{
  public:
    void SetPercent(unsigned value)
    {
        m_percent = value;
        SetAccessibleName(std::to_wstring(value) + L"%");
        Invalidate();
    }

  private:
    Size OnMeasure(Size available) override
    {
        return {available.width, kSmall};
    }
    void OnRender(Canvas& canvas, const Theme& theme) override
    {
        auto rect = Bounds();
        canvas.Rounded(rect, kSmall / 2, theme.controlBorder);
        rect.width *= static_cast<float>(m_percent) / 100.0f;
        if (rect.width > 0)
            canvas.Rounded(rect, kSmall / 2, theme.accent);
    }
    unsigned m_percent = 0;
};

class UpdatePanel final : public Element
{
  public:
    explicit UpdatePanel(AppContext& context) : m_store(context.configStore), m_interactive(context.interactive)
    {
        auto& column = AddChildElement<StackPanel>(*this, Orientation::Vertical, kGap);
        m_card = &AddChildElement<SettingsCard>(column, L"\uE895", Tr("settings.update.title"));
        auto& actions = AddChildElement<StackPanel>(*m_card, Orientation::Horizontal);
        m_check = &AddChildElement<Button>(actions, Tr("settings.update.check"));
        m_download = &AddChildElement<Button>(actions, Tr("settings.update.download"), ButtonStyle::Accent);
        m_install = &AddChildElement<Button>(actions, Tr("settings.update.install"), ButtonStyle::Accent);
        m_progress = &AddChildElement<ProgressBar>(column);
        m_notes = &AddChildElement<TextBlock>(column, L"", TextLevel::Body, true, false);
        auto& automatic = AddChildElement<SettingsCard>(column, L"\uE823", Tr("settings.update.automatic"),
                                                        Tr("settings.update.interval"));
        m_toggle = &AddChildElement<ToggleSwitch>(automatic, L"", m_store && m_store->Get(general::kCheckUpdates));
        m_toggle->SetAccessibleName(Tr("settings.update.automatic"));
        m_toggle->SetEnabled(m_store != nullptr);
        m_toggle->onChanged = [this, &automatic](bool enabled) {
            if (!m_store || enabled == m_store->Get(general::kCheckUpdates))
                return;
            if (FAILED(m_store->Set(general::kCheckUpdates, enabled)))
            {
                m_toggle->SetChecked(!enabled);
                automatic.SetDescription(Tr("settings.update.save_failed"));
                return;
            }
            automatic.SetDescription(Tr("settings.update.interval"));
            if (m_phase == Phase::Hint || m_phase == Phase::Idle)
                m_phase = updater::HasUpdateHint(*m_store) ? Phase::Hint : Phase::Idle;
        };
        m_check->onClick = [this] { Start(Phase::Checking); };
        m_download->onClick = [this] { Start(Phase::Downloading); };
        m_install->onClick = [this] { Start(Phase::Installing); };
        if (m_store && updater::HasUpdateHint(*m_store))
            m_phase = Phase::Hint;
    }

    ~UpdatePanel() override
    {
        if (m_owner)
            ::RemoveWindowSubclass(m_owner, OnMessage, reinterpret_cast<UINT_PTR>(this));
    }

    bool SelfTest()
    {
        if (m_interactive || !m_store)
            return false;
        m_update.version = {1, 2, 3, 4};
        m_update.releaseProof = "test";
        m_update.releaseNotesZh = "更新说明";
        m_update.releaseNotesEn = "Release notes";
        const auto layout = [&](Phase phase, bool verified = true, unsigned percent = 0) {
            Show(phase, verified, percent);
            const auto size = Element::OnMeasure({560, kPageHeight});
            Arrange({0, 0, size.width, size.height});
            return size.height > 0 && m_card->Bounds().width > 0;
        };
        const bool original = m_toggle->Checked();
        m_toggle->SetChecked(!original);
        const bool changed = m_store->Get(general::kCheckUpdates) != original;
        m_toggle->SetChecked(original);
        if (!changed || m_store->Get(general::kCheckUpdates) != original)
            return false;
        if (!layout(Phase::Hint) || m_card->Description() != Tr("settings.update.hint") || !layout(Phase::Checking) ||
            m_check->Enabled() || !layout(Phase::Current) || m_card->Description() != Tr("settings.update.current"))
            return false;
        const auto* notes = I18n::Global().ActiveLocale() == Locale::ZhCN ? L"更新说明" : L"Release notes";
        if (!layout(Phase::Available) || !m_download->Visible() || !m_download->Enabled() || !m_notes->Visible() ||
            m_notes->AccessibleName() != notes || m_card->Description().find(L"1.2.3.4") == std::wstring_view::npos ||
            !layout(Phase::Available, false) || m_download->Visible() || m_install->Visible() || !m_check->Visible() ||
            m_card->Description() != Tr("settings.update.untrusted"))
            return false;
        if (!layout(Phase::Downloading, true, 42) || m_download->Enabled() || !m_progress->Visible() ||
            m_progress->Bounds().width <= 0 || m_progress->AccessibleName() != L"42%" ||
            !layout(Phase::Downloading, true, 100) || m_card->Description() != Tr("settings.update.verifying"))
            return false;
        if (!layout(Phase::Ready) || !m_install->Visible() || !m_install->Enabled() || m_download->Visible() ||
            m_progress->Visible() || !layout(Phase::Installing) || m_install->Enabled())
            return false;
        for (const auto answer : {kInstallNow, kLater, IDCANCEL})
        {
            const auto accepted = ConfirmInstall(nullptr, [answer](const TASKDIALOGCONFIG* dialog, int* choice) {
                if (dialog->nDefaultButton != kLater || dialog->cButtons != 2 ||
                    dialog->pButtons[0].nButtonID != kInstallNow || dialog->pButtons[1].nButtonID != kLater ||
                    std::wstring_view(dialog->pButtons[0].pszButtonText) != Tr("settings.update.install") ||
                    std::wstring_view(dialog->pButtons[1].pszButtonText) != Tr("settings.update.later"))
                    return E_FAIL;
                *choice = answer;
                return S_OK;
            });
            if (accepted != (answer == kInstallNow))
                return false;
        }
        if (ConfirmInstall(nullptr, [](const TASKDIALOGCONFIG*, int* choice) {
                *choice = kInstallNow;
                return E_FAIL;
            }))
            return false;
        m_error = TRUST_E_BAD_DIGEST;
        if (!layout(Phase::CheckFailed) || m_card->Description() != Tr("settings.update.untrusted") ||
            m_download->Visible() || m_install->Visible())
            return false;
        m_error = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        if (!layout(Phase::InstallFailed) || m_progress->Visible() || !m_check->Enabled() ||
            !layout(Phase::CheckFailed) || !m_check->Enabled() ||
            m_card->Description().find(L"0x800705B4") == std::wstring_view::npos || !layout(Phase::Started))
            return false;
        return !m_download->Visible() && m_card->Description() == Tr("settings.update.started");
    }

  private:
    Size OnMeasure(Size available) override
    {
        // 只有 UI 线程访问控件。工作线程发布结果后使窗口失效，切回页面时也会重新测量。
        const auto phase = m_phase.load();
        const auto percent = m_percent.load();
        const auto locale = I18n::Global().ActiveLocale();
        if (m_displayed != phase || m_displayedPercent != percent || m_displayedLocale != locale)
        {
            Show(phase, phase == Phase::Available && !m_update.releaseProof.empty(), percent);
            m_displayedLocale = locale;
            m_displayed = phase;
            m_displayedPercent = percent;
        }
        return Element::OnMeasure(available);
    }

    void Show(Phase phase, bool verified, unsigned percent)
    {
        const bool downloading = phase == Phase::Downloading;
        const bool available = phase == Phase::Available;
        m_progress->SetVisible(downloading);
        const bool ready = phase == Phase::Ready;
        const bool installing = phase == Phase::Installing;
        m_notes->SetVisible((available && verified) || downloading || ready);
        m_download->SetVisible(downloading || (available && verified));
        m_install->SetVisible(ready || installing);
        m_install->SetEnabled(ready);
        m_check->SetVisible(!m_download->Visible() && !m_install->Visible());
        m_check->SetEnabled(m_store && phase != Phase::Checking && phase != Phase::Started);
        m_download->SetEnabled(available && verified);

        std::wstring status;
        switch (phase)
        {
        case Phase::Idle:
            break;
        case Phase::Hint:
            status = Tr("settings.update.hint");
            break;
        case Phase::Checking:
            status = Tr("settings.update.checking");
            break;
        case Phase::Current:
            status = Tr("settings.update.current");
            break;
        case Phase::Available: {
            if (!verified)
            {
                status = Tr("settings.update.untrusted");
                break;
            }
            const auto& v = m_update.version;
            status = std::format(L"{} {}.{}.{}.{}", Tr("settings.update.found"), v.major, v.minor, v.build, v.revision);
            const bool chinese = I18n::Global().ActiveLocale() == Locale::ZhCN;
            const auto& preferred = chinese ? m_update.releaseNotesZh : m_update.releaseNotesEn;
            const auto& fallback = chinese ? m_update.releaseNotesEn : m_update.releaseNotesZh;
            m_notes->SetText(base::core::Utf8ToWide(preferred.empty() ? fallback : preferred));
            break;
        }
        case Phase::Downloading:
            m_progress->SetPercent(percent);
            status = percent == 100 ? Tr("settings.update.verifying")
                                    : std::format(L"{} {}%", Tr("settings.update.downloading"), percent);
            break;
        case Phase::Ready:
            status = Tr("settings.update.ready");
            break;
        case Phase::Installing:
            status = Tr("settings.update.verifying");
            break;
        case Phase::Started:
            status = Tr("settings.update.started");
            break;
        case Phase::CheckFailed:
        case Phase::InstallFailed:
            if (m_error == TRUST_E_BAD_DIGEST || m_error == TRUST_E_NOSIGNATURE ||
                m_error == TRUST_E_SUBJECT_NOT_TRUSTED)
            {
                status = Tr("settings.update.untrusted");
                break;
            }
            status = std::format(
                L"{} (0x{:08X})",
                Tr(phase == Phase::CheckFailed ? "settings.update.check_failed" : "settings.update.install_failed"),
                static_cast<DWORD>(m_error));
            break;
        }
        m_card->SetDescription(std::move(status));
    }

    static LRESULT CALLBACK OnMessage(HWND owner, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id,
                                      DWORD_PTR data) noexcept
    {
        if (message != kAskInstall)
            return ::DefSubclassProc(owner, message, wParam, lParam);
        auto* panel = reinterpret_cast<UpdatePanel*>(data);
        if (!panel->m_promptPending || panel->m_phase != Phase::Ready)
            return 0;
        panel->m_promptPending = false;
        try
        {
            const bool install = ConfirmInstall(owner, [](const TASKDIALOGCONFIG* dialog, int* choice) {
                return ::TaskDialogIndirect(dialog, choice, nullptr, nullptr);
            });
            // 模态对话框内可收到关闭消息。再次确认页面仍属于当前窗口。
            DWORD_PTR current = 0;
            if (install && ::GetWindowSubclass(owner, OnMessage, id, &current) && current == data)
                panel->Start(Phase::Installing);
        }
        catch (...)
        {
            // 保留页面的立即安装按钮，弹窗异常绝不视作确认。
        }
        return 0;
    }

    void Start(Phase action) noexcept
    {
        const HWND window = Window();
        const auto phase = m_phase.load();
        if (!m_interactive || !window || !m_store)
            return;
        if (action == Phase::Checking)
        {
            if (phase != Phase::Idle && phase != Phase::Hint && phase != Phase::Current &&
                phase != Phase::CheckFailed && phase != Phase::InstallFailed)
                return;
        }
        else if (action == Phase::Downloading)
        {
            if (phase != Phase::Available || m_update.releaseProof.empty())
                return;
            if (!m_owner && ::SetWindowSubclass(window, OnMessage, reinterpret_cast<UINT_PTR>(this),
                                                reinterpret_cast<DWORD_PTR>(this)))
                m_owner = window;
            m_promptPending = m_owner != nullptr;
        }
        else if (action != Phase::Installing || phase != Phase::Ready)
            return;
        m_displayed.reset();
        m_percent = 0;
        m_phase = action;
        Invalidate();
        try
        {
            m_worker = std::jthread([this, window, action](std::stop_token token) noexcept {
                Phase finished = action == Phase::Checking ? Phase::CheckFailed : Phase::InstallFailed;
                try
                {
                    if (action == Phase::Installing)
                    {
                        m_error = m_session.Install(token);
                        if (SUCCEEDED(m_error))
                            finished = Phase::Started;
                    }
                    else if (action == Phase::Downloading)
                    {
                        m_error = m_session.Download(
                            m_update,
                            [this, window](uint64_t bytes, uint64_t total) {
                                const auto percent = static_cast<unsigned>(bytes * 100 / total);
                                if (m_percent.exchange(percent) != percent)
                                    ::InvalidateRect(window, nullptr, FALSE);
                            },
                            token);
                        if (SUCCEEDED(m_error))
                            finished = Phase::Ready;
                    }
                    else
                    {
                        auto result = updater::CheckStable(*m_store, token);
                        m_error = result.Error();
                        if (result)
                        {
                            finished = Phase::Current;
                            if (result.Value())
                            {
                                m_update = std::move(*result.Value());
                                finished = Phase::Available;
                            }
                        }
                    }
                }
                catch (...)
                {
                    m_error = E_FAIL;
                }
                if (token.stop_requested())
                    return;
                m_phase = finished;
                ::InvalidateRect(window, nullptr, FALSE);
                if (finished == Phase::Ready)
                    (void)::PostMessageW(window, kAskInstall, 0, 0);
            });
        }
        catch (...)
        {
            m_error = E_FAIL;
            m_phase = action == Phase::Checking ? Phase::CheckFailed : Phase::InstallFailed;
        }
    }

    base::config::ConfigStore* m_store;
    bool m_interactive;
    SettingsCard* m_card{};
    Button* m_check{};
    Button* m_download{};
    ProgressBar* m_progress{};
    TextBlock* m_notes{};
    Button* m_install{};
    HWND m_owner{};
    bool m_promptPending = false;
    updater::UpdateSession m_session;
    ToggleSwitch* m_toggle{};
    std::optional<Phase> m_displayed;
    Locale m_displayedLocale{};
    unsigned m_displayedPercent{};
    std::atomic<Phase> m_phase{Phase::Idle};
    std::atomic<unsigned> m_percent{};
    updater::AvailableUpdate m_update;
    HRESULT m_error = S_OK;
    // 最先析构，在窗口与所有进度数据仍有效时取消并等待后台操作。
    std::jthread m_worker;
};
} // namespace

void AddUpdatePanel(ui::framework::Element& parent, AppContext& context)
{
    AddChildElement<UpdatePanel>(parent, context);
}

bool SelfTestUpdatePanel(AppContext& context)
{
    return UpdatePanel(context).SelfTest();
}
} // namespace gp::apps::settings
