#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/i18n.h>
#include <gp/ui/framework/metrics.h>

#include "app_context.h"
#include "taskbar_transparency/taskbar_transparency_page.h"
#include "taskbar_transparency/taskbar_transparency_vm.h"
#include "taskbar_transparency/write_throttler.h"

#include <gtest/gtest.h>

#include <chrono>
#include <objbase.h>
#include <string>
#include <string_view>
#include <thread>

namespace
{

namespace tt = gp::contracts::settings::taskbar_transparency;
using gp::apps::settings::AppContext;
using gp::apps::settings::TaskbarTransparencyPage;
using gp::apps::settings::TaskbarTransparencyViewModel;
using gp::apps::settings::WriteThrottler;
using gp::base::config::Color;
using gp::base::config::ColorFromArgb;
using gp::base::config::ConfigStore;
using gp::base::config::CreateMemoryBackend;
using gp::base::config::CreateRegistryBackend;
using gp::contracts::settings::TaskbarEffect;
using gp::contracts::settings::TaskbarShape;
using gp::contracts::settings::TaskbarState;
using gp::ui::framework::I18n;
using gp::ui::framework::LanguagePreference;
using gp::ui::framework::PreviewEffect;
using gp::ui::framework::PreviewShape;
using gp::ui::framework::SettingsExpander;
using gp::ui::framework::Tr;

TEST(WriteThrottlerTest, Enforces50MsIntervalAndFlushesFinalValue)
{
    int commits = 0;
    WriteThrottler throttler(std::chrono::milliseconds(50), [&] { ++commits; });
    const auto t0 = WriteThrottler::Clock::now();

    // 首次触发立即提交（前沿）
    EXPECT_TRUE(throttler.Trigger(t0));
    EXPECT_EQ(commits, 1);
    EXPECT_FALSE(throttler.HasPending());

    // 50ms 窗口内连续触发被合并
    EXPECT_FALSE(throttler.Trigger(t0 + std::chrono::milliseconds(10)));
    EXPECT_FALSE(throttler.Trigger(t0 + std::chrono::milliseconds(30)));
    EXPECT_FALSE(throttler.Trigger(t0 + std::chrono::milliseconds(49)));
    EXPECT_EQ(commits, 1);
    EXPECT_TRUE(throttler.HasPending());

    // 未到期 Tick 不提交，到达 50ms 后 Tick 提交尾沿最终值
    EXPECT_FALSE(throttler.Tick(t0 + std::chrono::milliseconds(49)));
    EXPECT_EQ(commits, 1);
    EXPECT_TRUE(throttler.Tick(t0 + std::chrono::milliseconds(50)));
    EXPECT_EQ(commits, 2);
    EXPECT_FALSE(throttler.HasPending());

    // 再次窗口内拖动，松开鼠标时调用 Flush 立即写入最终值
    EXPECT_FALSE(throttler.Trigger(t0 + std::chrono::milliseconds(60)));
    EXPECT_TRUE(throttler.HasPending());
    EXPECT_TRUE(throttler.Flush(t0 + std::chrono::milliseconds(65)));
    EXPECT_EQ(commits, 3);
    EXPECT_FALSE(throttler.HasPending());

    // 无待提交项时 Flush 为空操作
    EXPECT_FALSE(throttler.Flush(t0 + std::chrono::milliseconds(70)));
    EXPECT_EQ(commits, 3);

    // CancelPending 丢弃待提交状态且不触发回调
    EXPECT_FALSE(throttler.Trigger(t0 + std::chrono::milliseconds(75)));
    EXPECT_TRUE(throttler.HasPending());
    throttler.CancelPending();
    EXPECT_FALSE(throttler.HasPending());
    EXPECT_FALSE(throttler.Flush(t0 + std::chrono::milliseconds(80)));
    EXPECT_EQ(commits, 3);
}

TEST(TaskbarTransparencyVmTest, BidirectionalMappingPreviewAndReset)
{
    ConfigStore store(CreateMemoryBackend());
    TaskbarTransparencyViewModel vm(&store);

    // 1. 初始默认值与控件派生可见性/可用性
    EXPECT_TRUE(vm.State().enabled);
    EXPECT_EQ(vm.State().shape, TaskbarShape::FullWidth);
    EXPECT_FALSE(vm.IsCapsuleDetailsVisible());
    EXPECT_FALSE(vm.IsStateColorEnabled(TaskbarState::Desktop));
    EXPECT_FALSE(vm.IsStateColorEnabled(TaskbarState::Maximized));
    EXPECT_FALSE(vm.IsStateColorEnabled(TaskbarState::StartOpen));
    EXPECT_FALSE(vm.IsStateColorEnabled(TaskbarState::SearchOpen));
    EXPECT_FALSE(vm.IsStateColorEnabled(TaskbarState::TaskViewOpen));

    auto preview = vm.BuildPreviewAppearance();
    EXPECT_EQ(preview.shape, PreviewShape::FullWidth);
    EXPECT_EQ(preview.effect, PreviewEffect::Transparent);

    // 2. 切换任务栏形态 -> 自动展开胶囊细节、同步 ConfigStore 与动态预览
    const uint32_t rev0 = store.Revision();
    ASSERT_EQ(vm.SetShape(TaskbarShape::CapsuleDock), S_OK);
    EXPECT_TRUE(vm.IsCapsuleDetailsVisible());
    EXPECT_EQ(store.Get(tt::kShape), TaskbarShape::CapsuleDock);
    EXPECT_GT(store.Revision(), rev0);
    EXPECT_EQ(vm.BuildPreviewAppearance().shape, PreviewShape::CapsuleDock);

    ASSERT_EQ(vm.SetShape(TaskbarShape::SegmentedCapsule), S_OK);
    EXPECT_TRUE(vm.IsCapsuleDetailsVisible());
    EXPECT_EQ(vm.BuildPreviewAppearance().shape, PreviewShape::SegmentedCapsule);

    ASSERT_EQ(vm.SetExpandToFullOnMaximize(false), S_OK);
    EXPECT_FALSE(store.Get(tt::kExpandToFullOnMaximize));

    // 3. 桌面效果与颜色启用规则（仅纯色/亚克力/模糊可用）
    EXPECT_FALSE(TaskbarTransparencyViewModel::EffectUsesColor(TaskbarEffect::SystemDefault));
    EXPECT_FALSE(TaskbarTransparencyViewModel::EffectUsesColor(TaskbarEffect::Transparent));
    EXPECT_TRUE(TaskbarTransparencyViewModel::EffectUsesColor(TaskbarEffect::SolidColor));
    EXPECT_TRUE(TaskbarTransparencyViewModel::EffectUsesColor(TaskbarEffect::Acrylic));
    EXPECT_TRUE(TaskbarTransparencyViewModel::EffectUsesColor(TaskbarEffect::Blur));

    ASSERT_EQ(vm.SetStateEffect(TaskbarState::Desktop, TaskbarEffect::Acrylic), S_OK);
    EXPECT_TRUE(vm.IsStateColorEnabled(TaskbarState::Desktop));
    EXPECT_EQ(vm.BuildPreviewAppearance().effect, PreviewEffect::Acrylic);

    // 4. 开始菜单状态独立覆盖开关
    ASSERT_EQ(vm.SetStateOverride(TaskbarState::StartOpen, true), S_OK);
    EXPECT_TRUE(store.Get(tt::kStartOpenOverride));
    EXPECT_TRUE(vm.IsStateColorEnabled(TaskbarState::StartOpen));

    // 5. 拖动滑块与取色器的 50ms 节流及松开刷盘
    const auto t0 = WriteThrottler::Clock::now();
    EXPECT_TRUE(vm.SetCapsuleCornerRadius(10U, t0));
    EXPECT_EQ(store.Get(tt::kCapsuleCornerRadius), 10U);

    // 窗口内继续拖动：ViewModel 状态立即反映（用于实时预览），但 ConfigStore 暂未写入
    EXPECT_FALSE(vm.SetCapsuleCornerRadius(32U, t0 + std::chrono::milliseconds(15)));
    EXPECT_FALSE(vm.SetCapsuleFloatMargin(12U, t0 + std::chrono::milliseconds(20)));
    EXPECT_FALSE(vm.SetCapsuleHorizontalPadding(28U, t0 + std::chrono::milliseconds(25)));
    const Color border = ColorFromArgb(0x88112233U);
    EXPECT_FALSE(vm.SetCapsuleBorderColor(border, t0 + std::chrono::milliseconds(30)));
    const Color desktopTint = ColorFromArgb(0xAA445566U);
    EXPECT_FALSE(vm.SetStateColor(TaskbarState::Desktop, desktopTint, t0 + std::chrono::milliseconds(35)));
    EXPECT_FALSE(vm.SetTransitionMs(450U, t0 + std::chrono::milliseconds(40)));

    EXPECT_EQ(vm.State().capsuleCornerRadius, 32U);
    EXPECT_EQ(store.Get(tt::kCapsuleCornerRadius), 10U);
    EXPECT_TRUE(vm.HasPendingWrites());

    // 松开后 Flush 一次性落盘所有脏字段并递增 Revision
    const uint32_t revBeforeFlush = store.Revision();
    EXPECT_TRUE(vm.FlushPendingWrites(t0 + std::chrono::milliseconds(42)));
    EXPECT_FALSE(vm.HasPendingWrites());
    EXPECT_EQ(store.Get(tt::kCapsuleCornerRadius), 32U);
    EXPECT_EQ(store.Get(tt::kCapsuleFloatMargin), 12U);
    EXPECT_EQ(store.Get(tt::kCapsuleHorizontalPadding), 28U);
    EXPECT_EQ(store.Get(tt::kCapsuleBorderColor), border);
    EXPECT_EQ(store.Get(tt::kDesktopColor), desktopTint);
    EXPECT_EQ(store.Get(tt::kTransitionMs), 450U);
    EXPECT_EQ(store.Revision(), revBeforeFlush + 1U);

    // 一键「标准椭圆胶囊」预设
    ASSERT_EQ(vm.ApplyStandardPillPreset(), S_OK);
    EXPECT_EQ(vm.State().capsuleCornerRadius, TaskbarTransparencyViewModel::kStandardPillCornerRadius);
    EXPECT_EQ(store.Get(tt::kCapsuleCornerRadius), TaskbarTransparencyViewModel::kStandardPillCornerRadius);

    // 6. 其他开关与恢复默认
    ASSERT_EQ(vm.SetHideBorder(false), S_OK);
    ASSERT_EQ(vm.SetApplyToSecondary(false), S_OK);
    ASSERT_EQ(vm.SetEnabled(false), S_OK);
    EXPECT_FALSE(store.Get(tt::kHideBorder));
    EXPECT_FALSE(store.Get(tt::kApplyToSecondary));
    EXPECT_FALSE(store.Get(tt::kEnabled));

    ASSERT_EQ(vm.ResetAllDefaults(), S_OK);
    EXPECT_TRUE(vm.State().enabled);
    EXPECT_EQ(vm.State().shape, TaskbarShape::FullWidth);
    EXPECT_FALSE(vm.IsCapsuleDetailsVisible());
    EXPECT_TRUE(vm.State().expandToFullOnMaximize);
    EXPECT_EQ(vm.State().capsuleCornerRadius, 24U);
    EXPECT_EQ(vm.State().capsuleFloatMargin, 4U);
    EXPECT_EQ(vm.State().capsuleHorizontalPadding, 12U);
    EXPECT_TRUE(vm.State().hideBorder);
    EXPECT_TRUE(vm.State().applyToSecondary);
    EXPECT_EQ(vm.State().transitionMs, 167U);
    EXPECT_FALSE(vm.State().states[static_cast<size_t>(TaskbarState::StartOpen)].overrideEnabled);
}

TEST(TaskbarTransparencyVmTest, ReloadsOnExternalStoreModification)
{
    ConfigStore store(CreateMemoryBackend());
    TaskbarTransparencyViewModel vm(&store);

    EXPECT_FALSE(vm.ReloadIfExternalChange());

    // 模拟外部进程修改配置
    ASSERT_EQ(store.Set(tt::kShape, TaskbarShape::SegmentedCapsule), S_OK);
    ASSERT_EQ(store.Set(tt::kTransitionMs, 300U), S_OK);
    ASSERT_EQ(store.BumpRevision(), S_OK);

    EXPECT_TRUE(vm.ReloadIfExternalChange());
    EXPECT_EQ(vm.State().shape, TaskbarShape::SegmentedCapsule);
    EXPECT_EQ(vm.State().transitionMs, 300U);
    EXPECT_FALSE(vm.ReloadIfExternalChange());
}

template <class T> T* FindControl(gp::ui::framework::Element& root, std::wstring_view name)
{
    for (const auto& child : root.Children())
    {
        if (auto* control = dynamic_cast<T*>(child.get()); control && control->AccessibleName() == name)
        {
            return control;
        }
        if (auto* match = FindControl<T>(*child, name))
        {
            return match;
        }
    }
    return nullptr;
}

TEST(TaskbarTransparencyPageTest, ExpanderDescriptionsTrackOverridesEffectsAndReset)
{
    ASSERT_EQ(I18n::Global().LoadFromResources(nullptr, LanguagePreference::EnUS), S_OK);
    ConfigStore store(CreateMemoryBackend());
    AppContext context;
    context.configStore = &store;
    context.interactive = false;
    gp::ui::framework::StackPanel root;
    TaskbarTransparencyPage page(context);
    page.BuildContent(root);
    const auto same = Tr("settings.common.same_as_desktop");
    const auto acrylic = Tr("settings.taskbar.effect.acrylic");
    const auto systemDefault = Tr("settings.taskbar.effect.system_default");
    auto* maximized = FindControl<SettingsExpander>(root, Tr("settings.taskbar.state.maximized"));
    ASSERT_NE(maximized, nullptr);
    EXPECT_EQ(maximized->Description(), systemDefault);
    page.OnShown();

    for (const auto key : {"settings.taskbar.state.maximized", "settings.taskbar.state.start_open",
                           "settings.taskbar.state.search_open", "settings.taskbar.state.task_view_open"})
    {
        const auto title = Tr(key);
        auto* expander = FindControl<SettingsExpander>(root, title);
        ASSERT_NE(expander, nullptr);
        EXPECT_FALSE(expander->Expanded());
        EXPECT_EQ(expander->Description(), expander == maximized ? systemDefault : same);
        auto* toggle = FindControl<gp::ui::framework::ToggleSwitch>(*expander, title);
        auto* radios = FindControl<gp::ui::framework::RadioButtons>(*expander, Tr("settings.taskbar.effect.label"));
        ASSERT_NE(toggle, nullptr);
        ASSERT_NE(radios, nullptr);
        expander->SetExpanded(true);
        toggle->SetChecked(true);
        EXPECT_EQ(expander->Description(), expander == maximized ? systemDefault : acrylic);
        ASSERT_EQ(radios->Select(static_cast<size_t>(TaskbarEffect::Blur)), S_OK);
        EXPECT_EQ(expander->Description(), Tr("settings.taskbar.effect.blur"));
        toggle->SetChecked(false);
        EXPECT_EQ(expander->Description(), same);
        toggle->SetChecked(true);
        expander->SetExpanded(false);
        EXPECT_EQ(expander->Description(), Tr("settings.taskbar.effect.blur"));
    }

    auto* reset = FindControl<gp::ui::framework::Button>(root, Tr("settings.taskbar.reset_defaults"));
    ASSERT_NE(reset, nullptr);
    ASSERT_TRUE(reset->onClick);
    reset->onClick();
    EXPECT_EQ(maximized->Description(), systemDefault);
    auto* start = FindControl<SettingsExpander>(root, Tr("settings.taskbar.state.start_open"));
    ASSERT_NE(start, nullptr);
    EXPECT_EQ(start->Description(), same);
    page.OnHidden();
}

TEST(TaskbarTransparencyPageTest, WatchesExternalRegistryChangesAndRefreshes)
{
    ASSERT_EQ(I18n::Global().LoadFromResources(nullptr, LanguagePreference::ZhCN), S_OK);

    GUID guid{};
    ASSERT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    const std::wstring testSubKey = L"Software\\GlassPill.Test\\" + gp::base::core::FormatGuid(guid);
    GP_SCOPE_EXIT
    {
        (void)::RegDeleteTreeW(HKEY_CURRENT_USER, testSubKey.c_str());
    };

    ConfigStore pageStore(CreateRegistryBackend(HKEY_CURRENT_USER, testSubKey));
    ASSERT_EQ(pageStore.Set(tt::kShape, TaskbarShape::FullWidth), S_OK);

    AppContext context;
    context.configStore = &pageStore;
    context.configWatchRoot = HKEY_CURRENT_USER;
    context.configWatchSubKey = testSubKey;
    context.interactive = true;

    gp::ui::framework::StackPanel root;
    TaskbarTransparencyPage page(context);
    page.BuildContent(root);
    page.OnShown();
    (void)root.Measure({gp::ui::framework::metrics::kPageWidth, gp::ui::framework::metrics::kPageHeight});
    root.Arrange({0.0f, 0.0f, gp::ui::framework::metrics::kPageWidth, gp::ui::framework::metrics::kPageHeight});

    EXPECT_EQ(page.ViewModel().State().shape, TaskbarShape::FullWidth);
    auto* search = FindControl<SettingsExpander>(root, Tr("settings.taskbar.state.search_open"));
    ASSERT_NE(search, nullptr);
    EXPECT_EQ(search->Description(), Tr("settings.common.same_as_desktop"));

    // 模拟外部进程写入同一注册表子树，验证 ConfigWatcher 自动刷新页面状态
    ConfigStore externalStore(CreateRegistryBackend(HKEY_CURRENT_USER, testSubKey));
    ASSERT_EQ(externalStore.Set(tt::kShape, TaskbarShape::CapsuleDock), S_OK);
    ASSERT_EQ(externalStore.Set(tt::kCapsuleCornerRadius, 36U), S_OK);
    ASSERT_EQ(externalStore.Set(tt::kSearchOpenEffect, TaskbarEffect::SolidColor), S_OK);
    ASSERT_EQ(externalStore.Set(tt::kSearchOpenOverride, true), S_OK);
    ASSERT_EQ(externalStore.BumpRevision(), S_OK);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    const auto solid = Tr("settings.taskbar.effect.solid_color");
    while (std::chrono::steady_clock::now() < deadline &&
           (page.ViewModel().State().shape != TaskbarShape::CapsuleDock || search->Description() != solid))
    {
        MSG msg{};
        while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE) != FALSE)
        {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }

    EXPECT_EQ(page.ViewModel().State().shape, TaskbarShape::CapsuleDock);
    EXPECT_EQ(page.ViewModel().State().capsuleCornerRadius, 36U);
    EXPECT_EQ(search->Description(), solid);
    page.OnHidden();
}

} // namespace
