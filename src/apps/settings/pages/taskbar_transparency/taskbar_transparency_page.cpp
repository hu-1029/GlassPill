#include "taskbar_transparency_page.h"

#include <gp/base/core/scope.h>
#include <gp/base/log/log.h>
#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/controls/settings_card.h>
#include <gp/ui/framework/i18n.h>
#include <gp/ui/framework/metrics.h>

#include <array>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gp::apps::settings
{

namespace
{

namespace tt = contracts::settings::taskbar_transparency;
using contracts::settings::kTaskbarStateCount;
using contracts::settings::TaskbarEffect;
using contracts::settings::TaskbarState;
using ui::framework::Button;
using ui::framework::Choice;
using ui::framework::Color;
using ui::framework::ColorPicker;
using ui::framework::EffectPreview;
using ui::framework::Element;
using ui::framework::InfoBar;
using ui::framework::Orientation;
using ui::framework::RadioButtons;
using ui::framework::SettingsCard;
using ui::framework::SettingsExpander;
using ui::framework::Severity;
using ui::framework::Slider;
using ui::framework::StackPanel;
using ui::framework::TextBlock;
using ui::framework::TextLevel;
using ui::framework::ToggleSwitch;
using ui::framework::Tr;
using namespace ui::framework::metrics;

constexpr UINT kMsgConfigExternalChange = WM_APP + 0x20U;
constexpr UINT_PTR kTimerThrottleFlush = 1U;
constexpr UINT kThrottleTimerMs = 50U;
constexpr wchar_t kTaskbarNotifyClass[] = L"GlassPill.Settings.TaskbarNotify";

// 单选项与折叠标题按 TaskbarEffect 的枚举顺序共用词条。
constexpr std::array<std::string_view, 4> kEffectKeys = {
    "settings.taskbar.effect.system_default", "settings.taskbar.effect.transparent",
    "settings.taskbar.effect.solid_color", "settings.taskbar.effect.acrylic"};
static_assert(kEffectKeys.size() == static_cast<size_t>(TaskbarEffect::Acrylic) + 1U);

[[nodiscard]] std::vector<Choice> BuildEffectChoices()
{
    std::vector<Choice> choices;
    choices.reserve(kEffectKeys.size());
    for (const auto key : kEffectKeys)
    {
        choices.push_back(Choice{Tr(key), {}});
    }
    return choices;
}

[[nodiscard]] std::wstring StateTitleKey(TaskbarState state)
{
    switch (state)
    {
    case TaskbarState::Maximized:
        return Tr("settings.taskbar.state.maximized");
    case TaskbarState::StartOpen:
        return Tr("settings.taskbar.state.start_open");
    case TaskbarState::SearchOpen:
        return Tr("settings.taskbar.state.search_open");
    case TaskbarState::TaskViewOpen:
        return Tr("settings.taskbar.state.task_view_open");
    case TaskbarState::Desktop:
    default:
        return Tr("settings.taskbar.state.desktop");
    }
}

[[nodiscard]] std::wstring StateIconGlyph(TaskbarState state)
{
    switch (state)
    {
    case TaskbarState::Maximized:
        return L"\uE740";
    case TaskbarState::StartOpen:
        return L"\uE8A9";
    case TaskbarState::SearchOpen:
        return L"\uE721";
    case TaskbarState::TaskViewOpen:
        return L"\uE7C4";
    case TaskbarState::Desktop:
    default:
        return L"\uE7F4";
    }
}

} // namespace

TaskbarTransparencyPage::TaskbarTransparencyPage(AppContext& context) noexcept
    : m_context(context), m_vm(context.configStore)
{
}

TaskbarTransparencyPage::~TaskbarTransparencyPage()
{
    StopConfigWatcher();
    (void)m_vm.FlushPendingWrites();
    if (m_notifyHwnd != nullptr)
    {
        ::DestroyWindow(m_notifyHwnd);
        m_notifyHwnd = nullptr;
    }
}

std::wstring TaskbarTransparencyPage::Title() const
{
    return Tr("settings.nav.taskbar");
}

std::wstring TaskbarTransparencyPage::Icon() const
{
    return L"\uE790";
}

void TaskbarTransparencyPage::BuildContent(Element& root)
{
    AddChildElement<TextBlock>(root, Tr("settings.taskbar.title"), TextLevel::Title);

    m_feedbackBar = &AddChildElement<InfoBar>(root, Severity::Info, L"");
    m_feedbackBar->SetVisible(false);

    // 1. 顶部：功能总开关 + EffectPreview 动态预览
    auto& enableCard = AddChildElement<SettingsCard>(root, L"\uE790", Tr("settings.taskbar.enabled.title"),
                                                     Tr("settings.taskbar.enabled.desc"));
    m_enabledToggle = &AddChildElement<ToggleSwitch>(enableCard, L"", true);
    m_enabledToggle->SetAccessibleName(Tr("settings.taskbar.enabled.title"));
    m_enabledToggle->onChanged = [this](bool checked) {
        if (m_syncing)
        {
            return;
        }
        (void)m_vm.SetEnabled(checked);
        UpdatePreview();
    };

    m_preview = &AddChildElement<EffectPreview>(root);

    // 2. 「桌面」材质卡片
    AddChildElement<TextBlock>(root, Tr("settings.taskbar.state.desktop"), TextLevel::Subtitle);
    auto& desktopControls = m_stateControls[static_cast<size_t>(TaskbarState::Desktop)];
    desktopControls.effectRadios = &AddChildElement<RadioButtons>(root, BuildEffectChoices(), 1U);
    desktopControls.effectRadios->SetAccessibleName(Tr("settings.taskbar.state.desktop"));
    desktopControls.effectRadios->onChanged = [this](size_t index) {
        if (m_syncing || index > static_cast<size_t>(TaskbarEffect::Acrylic))
        {
            return;
        }
        (void)m_vm.SetStateEffect(TaskbarState::Desktop, static_cast<TaskbarEffect>(index));
        UpdateStatePresentation(TaskbarState::Desktop);
        UpdatePreview();
    };

    auto& desktopColorCard = AddChildElement<SettingsCard>(root, L"\uE790", Tr("settings.taskbar.color.label"));
    desktopControls.colorPicker = &AddChildElement<ColorPicker>(desktopColorCard, tt::kDesktopColor.defaultValue);
    desktopControls.colorPicker->SetAccessibleName(Tr("settings.taskbar.color.label"));
    desktopControls.colorPicker->onChanged = [this](Color color) {
        if (m_syncing)
        {
            return;
        }
        if (!m_vm.SetStateColor(TaskbarState::Desktop, color))
        {
            ArmThrottleTimer();
        }
        UpdatePreview();
    };

    // 3. 按状态覆盖的 4 个 SettingsExpander（窗口最大化 / 开始菜单 / 搜索 / 任务视图）
    AddChildElement<TextBlock>(root, Tr("settings.taskbar.states.subtitle"), TextLevel::Subtitle);
    for (size_t i = 1U; i < kTaskbarStateCount; ++i)
    {
        const auto st = static_cast<TaskbarState>(i);
        auto& ctrl = m_stateControls[i];

        ctrl.expander = &AddChildElement<SettingsExpander>(root, StateIconGlyph(st), StateTitleKey(st));
        auto& body = AddChildElement<StackPanel>(*ctrl.expander, Orientation::Vertical, kGap);

        auto& overrideCard = AddChildElement<SettingsCard>(body, L"\uE713", Tr("settings.taskbar.state.override"));
        ctrl.overrideToggle = &AddChildElement<ToggleSwitch>(overrideCard, L"", false);
        ctrl.overrideToggle->SetAccessibleName(StateTitleKey(st));
        ctrl.overrideToggle->onChanged = [this, st](bool checked) {
            if (m_syncing)
            {
                return;
            }
            (void)m_vm.SetStateOverride(st, checked);
            UpdateStatePresentation(st);
        };

        ctrl.sameAsDesktopText =
            &AddChildElement<TextBlock>(body, Tr("settings.common.same_as_desktop"), TextLevel::Caption);

        ctrl.overridePanel = &AddChildElement<StackPanel>(body, Orientation::Vertical, kGap);
        ctrl.effectRadios = &AddChildElement<RadioButtons>(*ctrl.overridePanel, BuildEffectChoices(),
                                                           static_cast<size_t>(tt::EffectSetting(st).defaultValue));
        ctrl.effectRadios->SetAccessibleName(Tr("settings.taskbar.effect.label"));
        ctrl.effectRadios->onChanged = [this, st](size_t index) {
            if (m_syncing || index > static_cast<size_t>(TaskbarEffect::Acrylic))
            {
                return;
            }
            (void)m_vm.SetStateEffect(st, static_cast<TaskbarEffect>(index));
            UpdateStatePresentation(st);
        };

        auto& colorCard =
            AddChildElement<SettingsCard>(*ctrl.overridePanel, L"\uE790", Tr("settings.taskbar.color.label"));
        ctrl.colorPicker = &AddChildElement<ColorPicker>(colorCard, tt::ColorSetting(st).defaultValue);
        ctrl.colorPicker->SetAccessibleName(Tr("settings.taskbar.color.label"));
        ctrl.colorPicker->onChanged = [this, st](Color color) {
            if (m_syncing)
            {
                return;
            }
            if (!m_vm.SetStateColor(st, color))
            {
                ArmThrottleTimer();
            }
        };
    }

    // 4. 其他选项：隐藏顶部分割线、应用到副屏任务栏、过渡时长 Slider (0-1000 ms，步长 10)
    AddChildElement<TextBlock>(root, Tr("settings.taskbar.other.subtitle"), TextLevel::Subtitle);

    auto& hideBorderCard = AddChildElement<SettingsCard>(root, L"\uE8C8", Tr("settings.taskbar.hide_border.title"),
                                                         Tr("settings.taskbar.hide_border.desc"));
    m_hideBorderToggle = &AddChildElement<ToggleSwitch>(hideBorderCard, L"", true);
    m_hideBorderToggle->SetAccessibleName(Tr("settings.taskbar.hide_border.title"));
    m_hideBorderToggle->onChanged = [this](bool checked) {
        if (m_syncing)
        {
            return;
        }
        (void)m_vm.SetHideBorder(checked);
        UpdatePreview();
    };

    auto& secondaryCard = AddChildElement<SettingsCard>(root, L"\uE7F4", Tr("settings.taskbar.apply_secondary.title"),
                                                        Tr("settings.taskbar.apply_secondary.desc"));
    m_applySecondaryToggle = &AddChildElement<ToggleSwitch>(secondaryCard, L"", true);
    m_applySecondaryToggle->SetAccessibleName(Tr("settings.taskbar.apply_secondary.title"));
    m_applySecondaryToggle->onChanged = [this](bool checked) {
        if (m_syncing)
        {
            return;
        }
        (void)m_vm.SetApplyToSecondary(checked);
    };

    auto& transitionCard = AddChildElement<SettingsCard>(root, L"\uE916", Tr("settings.taskbar.transition_ms.title"),
                                                         Tr("settings.taskbar.transition_ms.desc"));
    m_transitionValue = &AddChildElement<TextBlock>(transitionCard, L"167 ms", TextLevel::Body, false);
    const double transMin = static_cast<double>(tt::kTransitionMsMin);
    const double transMax = static_cast<double>(tt::kTransitionMsMax);
    const double transDef = static_cast<double>(tt::kTransitionMs.defaultValue);
    m_transitionSlider = &AddChildElement<Slider>(root, transMin, transMax, 10.0, transDef);
    m_transitionSlider->SetAccessibleName(Tr("settings.taskbar.transition_ms.title"));
    m_transitionSlider->onChanged = [this](double value) {
        if (m_syncing)
        {
            return;
        }
        const auto ms = static_cast<uint32_t>(value);
        if (m_transitionValue != nullptr)
        {
            m_transitionValue->SetText(std::format(L"{} ms", ms));
        }
        if (!m_vm.SetTransitionMs(ms))
        {
            ArmThrottleTimer();
        }
    };
    m_transitionSlider->onDragCompleted = [this](double) {
        CancelThrottleTimer();
        (void)m_vm.FlushPendingWrites();
    };

    // 5. 底部：「恢复默认」按钮
    auto& footer = AddChildElement<StackPanel>(root, Orientation::Horizontal, kGap);
    auto& resetButton = AddChildElement<Button>(footer, Tr("settings.taskbar.reset_defaults"));
    resetButton.onClick = [this] {
        CancelThrottleTimer();
        (void)m_vm.ResetAllDefaults();
        SyncControlsFromViewModel();
        if (m_feedbackBar != nullptr)
        {
            m_feedbackBar->SetMessage(Severity::Success, Tr("settings.taskbar.reset_done"));
            m_feedbackBar->SetVisible(true);
        }
    };

    SyncControlsFromViewModel();
}

void TaskbarTransparencyPage::OnShown()
{
    m_vm.LoadFromStore();
    SyncControlsFromViewModel();
    if (m_context.interactive)
    {
        StartConfigWatcher();
    }
}

void TaskbarTransparencyPage::OnHidden()
{
    StopConfigWatcher();
    CancelThrottleTimer();
    (void)m_vm.FlushPendingWrites();
    if (m_notifyHwnd != nullptr)
    {
        ::DestroyWindow(m_notifyHwnd);
        m_notifyHwnd = nullptr;
    }
}

void TaskbarTransparencyPage::SyncControlsFromViewModel() noexcept
{
    m_syncing = true;
    GP_SCOPE_EXIT
    {
        m_syncing = false;
    };

    try
    {
        const auto& st = m_vm.State();

        if (m_enabledToggle != nullptr)
        {
            m_enabledToggle->SetChecked(st.enabled);
        }
        for (size_t i = 0U; i < kTaskbarStateCount; ++i)
        {
            const auto state = static_cast<TaskbarState>(i);
            const auto& entry = st.states[i];
            auto& ctrl = m_stateControls[i];

            if (ctrl.overrideToggle != nullptr)
            {
                ctrl.overrideToggle->SetChecked(entry.overrideEnabled);
            }
            if (ctrl.effectRadios != nullptr)
            {
                (void)ctrl.effectRadios->Select(static_cast<size_t>(entry.effect));
            }
            if (ctrl.colorPicker != nullptr)
            {
                ctrl.colorPicker->SetValue(entry.color);
            }
            UpdateStatePresentation(state);
        }

        if (m_hideBorderToggle != nullptr)
        {
            m_hideBorderToggle->SetChecked(st.hideBorder);
        }
        if (m_applySecondaryToggle != nullptr)
        {
            m_applySecondaryToggle->SetChecked(st.applyToSecondary);
        }
        if (m_transitionSlider != nullptr)
        {
            (void)m_transitionSlider->SetValue(static_cast<double>(st.transitionMs));
        }
        if (m_transitionValue != nullptr)
        {
            m_transitionValue->SetText(std::format(L"{} ms", st.transitionMs));
        }

        UpdatePreview();
    }
    catch (...)
    {
    }
}

void TaskbarTransparencyPage::UpdateStatePresentation(TaskbarState state)
{
    const auto index = static_cast<size_t>(state);
    const auto& entry = m_vm.State().states[index];
    const auto& ctrl = m_stateControls[index];
    if (ctrl.expander != nullptr)
    {
        ctrl.expander->SetDescription(entry.overrideEnabled ? Tr(kEffectKeys[static_cast<size_t>(entry.effect)])
                                                            : Tr("settings.common.same_as_desktop"));
        ctrl.sameAsDesktopText->SetVisible(!entry.overrideEnabled);
        ctrl.overridePanel->SetVisible(entry.overrideEnabled);
    }
    if (ctrl.colorPicker != nullptr)
    {
        ctrl.colorPicker->SetEnabled(m_vm.IsStateColorEnabled(state));
    }
}

void TaskbarTransparencyPage::UpdatePreview() noexcept
{
    if (m_preview != nullptr)
    {
        m_preview->SetAppearance(m_vm.BuildPreviewAppearance());
    }
}

void TaskbarTransparencyPage::ArmThrottleTimer() noexcept
{
    if (m_notifyHwnd != nullptr)
    {
        (void)::SetTimer(m_notifyHwnd, kTimerThrottleFlush, kThrottleTimerMs, nullptr);
    }
}

void TaskbarTransparencyPage::CancelThrottleTimer() noexcept
{
    if (m_notifyHwnd != nullptr)
    {
        (void)::KillTimer(m_notifyHwnd, kTimerThrottleFlush);
    }
}

void TaskbarTransparencyPage::StartConfigWatcher() noexcept
{
    if (m_notifyHwnd == nullptr)
    {
        WNDCLASSW wc{};
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpfnWndProc = &TaskbarTransparencyPage::NotifyWndProc;
        wc.lpszClassName = kTaskbarNotifyClass;
        if (::RegisterClassW(&wc) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        {
            return;
        }
        m_notifyHwnd =
            ::CreateWindowExW(0U, kTaskbarNotifyClass, L"", 0U, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, this);
        if (m_notifyHwnd == nullptr)
        {
            return;
        }
    }

    if (m_context.configWatchRoot == nullptr || m_context.configWatchSubKey.empty())
    {
        return;
    }

    const HWND targetHwnd = m_notifyHwnd;
    const HRESULT hr = m_watcher.Start(
        m_context.configWatchRoot, m_context.configWatchSubKey,
        [targetHwnd]() noexcept { (void)::PostMessageW(targetHwnd, kMsgConfigExternalChange, 0U, 0L); }, 50U);
    if (FAILED(hr))
    {
        GP_LOG_WARN("settings", "failed to start taskbar ConfigWatcher: hr=0x{:08X}", static_cast<uint32_t>(hr));
    }
}

void TaskbarTransparencyPage::StopConfigWatcher() noexcept
{
    m_watcher.Stop();
}

void TaskbarTransparencyPage::HandleExternalConfigChanged() noexcept
{
    if (m_vm.ReloadIfExternalChange())
    {
        SyncControlsFromViewModel();
    }
}

LRESULT CALLBACK TaskbarTransparencyPage::NotifyWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) noexcept
{
    auto* self = reinterpret_cast<TaskbarTransparencyPage*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE)
    {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = static_cast<TaskbarTransparencyPage*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }

    if (self != nullptr)
    {
        if (message == kMsgConfigExternalChange)
        {
            self->HandleExternalConfigChanged();
            return 0;
        }
        if (message == WM_TIMER && wParam == kTimerThrottleFlush)
        {
            self->CancelThrottleTimer();
            (void)self->m_vm.FlushPendingWrites();
            return 0;
        }
    }

    if (message == WM_NCDESTROY)
    {
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    }
    return ::DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace gp::apps::settings
