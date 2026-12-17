#include <gp/ui/framework/app_window.h>
#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/controls/check_box.h>
#include <gp/ui/framework/controls/color_picker.h>
#include <gp/ui/framework/controls/combo_box.h>
#include <gp/ui/framework/controls/effect_preview.h>
#include <gp/ui/framework/controls/info_bar.h>
#include <gp/ui/framework/controls/navigation_view.h>
#include <gp/ui/framework/controls/number_box.h>
#include <gp/ui/framework/controls/settings_expander.h>
#include <gp/ui/framework/controls/slider.h>
#include <gp/ui/framework/controls/text_block.h>
#include <gp/ui/framework/metrics.h>

#include <algorithm>
#include <memory>
#include <new>
#include <utility>
#include <vector>

namespace
{
using namespace gp::ui::framework;
using namespace metrics;

template <class T, class... Args> T& Add(Element& parent, Args&&... args)
{
    auto child = std::make_unique<T>(std::forward<Args>(args)...);
    auto& view = *child;
    if (FAILED(parent.AddChild(std::move(child))))
        throw std::bad_alloc{};
    return view;
}

void BuildInputs(Element& page)
{
    Add<TextBlock>(page, L"基础控件", TextLevel::Title);
    Add<TextBlock>(page, L"按 Tab 或 Shift + Tab 移动焦点，用空格或回车操作。选择列表支持方向键，按 Esc 可取消预选。");
    Add<TextBlock>(page, L"按钮", TextLevel::Subtitle);
    auto& actions = Add<StackPanel>(page, Orientation::Horizontal, kGap);
    auto& primary = Add<Button>(actions, L"应用", ButtonStyle::Accent);
    auto& reset = Add<Button>(actions, L"重置");
    auto& link = Add<HyperlinkButton>(actions, L"键盘帮助");
    Add<Button>(actions, L"不可用").SetEnabled(false);
    auto& status = Add<InfoBar>(page, Severity::Info, L"更改下面的选项，然后选择“应用”。");
    Add<TextBlock>(page, L"选择与切换", TextLevel::Subtitle);
    auto& toggle = Add<ToggleSwitch>(page, L"显示通知", true);
    auto& check = Add<CheckBox>(page, L"播放提示音");
    auto& combo = Add<ComboBox>(Add<StackPanel>(page, Orientation::Horizontal),
                                std::vector<std::wstring>{L"自动", L"中文（简体）", L"English"});
    auto& radio =
        Add<RadioButtons>(page, std::vector<Choice>{{L"始终显示", {}}, {L"仅在活动时显示", {}}, {L"隐藏", {}}});
    Add<TextBlock>(page, L"此处的选择仅用于展示，不会修改系统设置。", TextLevel::Caption);
    combo.SetAccessibleName(L"语言");
    radio.SetAccessibleName(L"显示方式");
    toggle.onChanged = [&check](bool enabled) { check.SetEnabled(enabled); };
    primary.onClick = [&status] { status.SetMessage(Severity::Success, L"已应用本页的示例选项。"); };
    link.onClick = [&status] { status.SetMessage(Severity::Info, L"聚焦单选组后，按上下方向键切换选项。"); };
    reset.onClick = [&] {
        toggle.SetChecked(true);
        check.SetChecked(false);
        combo.Select(0);
        radio.Select(0);
        status.SetMessage(Severity::Info, L"示例已重置。");
    };
}

void BuildAdvanced(Element& page)
{
    Add<TextBlock>(page, L"高级控件", TextLevel::Title);
    auto& preview = Add<EffectPreview>(page);
    auto& modes = Add<RadioButtons>(page, std::vector<Choice>{{L"透明", {}}, {L"纯色", {}}, {L"亚克力", {}}}, 2);
    modes.SetAccessibleName(L"预览材质");
    auto& picker =
        Add<ColorPicker>(Add<SettingsCard>(page, L"", L"颜色", L"输入八位 HEX 或按 Esc 收起"), Color{24, 40, 86, 144});
    picker.SetAccessibleName(L"任务栏颜色");
    auto& slider = Add<Slider>(page, 0, 255, 1, 144);
    slider.SetAccessibleName(L"不透明度");
    auto& number =
        Add<NumberBox>(Add<SettingsCard>(page, L"", L"不透明度", L"范围 0–255，输入后按回车"), 0, 255, 1, 144);
    number.SetAccessibleName(L"不透明度");
    modes.onChanged = [&](size_t index) { preview.SetEffect(static_cast<PreviewEffect>(index), picker.Value()); };
    picker.onChanged = [&](Color color) {
        slider.SetValue(color.a);
        number.SetValue(color.a);
        preview.SetEffect(static_cast<PreviewEffect>(modes.Selected()), color);
    };
    slider.onChanged = number.onChanged = [&](double value) {
        auto color = picker.Value();
        color.a = static_cast<uint8_t>(value);
        picker.SetValue(color);
    };
    modes.onChanged(modes.Selected());
}

void BuildCards(Element& page)
{
    Add<TextBlock>(page, L"设置卡片", TextLevel::Title);
    Add<TextBlock>(page, L"常规", TextLevel::Subtitle);
    auto& appearance = Add<SettingsCard>(page, L"\uE790", L"应用主题", L"预览下拉框的选择与取消操作");
    Add<ComboBox>(appearance, std::vector<std::wstring>{L"跟随系统", L"浅色", L"深色"});
    auto& sound = Add<SettingsCard>(page, L"\uE767", L"声音", L"打开或关闭示例提示音");
    Add<ToggleSwitch>(sound, L"", true);
    auto& more = Add<SettingsExpander>(page, L"\uE713", L"高级选项", L"展开查看附加设置");
    auto& options = Add<StackPanel>(more, Orientation::Vertical, kGap);
    Add<CheckBox>(options, L"在启动时检查更新", true);
    Add<CheckBox>(options, L"显示详细诊断");
    Add<CheckBox>(options, L"组织管理的选项", true).SetEnabled(false);
    auto& locked = Add<SettingsCard>(page, L"\uE72E", L"锁定的设置", L"此项当前不可用");
    Add<Button>(locked, L"修改");
    locked.SetEnabled(false);
}

void BuildMessages(Element& page)
{
    Add<TextBlock>(page, L"状态提示", TextLevel::Title);
    Add<TextBlock>(page, L"引擎状态示例", TextLevel::Subtitle);
    Add<InfoBar>(page, Severity::Info, L"正在读取引擎状态…");
    Add<InfoBar>(page, Severity::Success, L"引擎正在运行。");
    Add<InfoBar>(page, Severity::Warning, L"部分功能处于安全模式。");
    Add<InfoBar>(page, Severity::Error, L"无法连接到引擎，请稍后重试。");
    Add<TextBlock>(page, L"文字排版", TextLevel::Subtitle);
    Add<TextBlock>(page, L"缩小窗口宽度可以查看自动换行效果。长段落会随可用宽度重新测量，后面的内容也会跟随移动。");
    Add<TextBlock>(page, L"这是一个单行文本示例。可用空间不足时，文字末尾将出现省略号，避免内容越过容器的右边界。",
                   TextLevel::Body, false);
    Add<TextBlock>(page, L"说明文字使用较小的字号和次要文本颜色。", TextLevel::Caption);
}

class Gallery final : public Element
{
  public:
    Gallery()
    {
        auto& rail = Add<StackPanel>(*this, Orientation::Vertical, kSection);
        Add<TextBlock>(rail, L"GlassPill", TextLevel::Subtitle);
        auto& nav = Add<NavigationView>(rail, std::vector<Choice>{{L"基础控件", L"\uE8A5"},
                                                                  {L"设置卡片", L"\uE713"},
                                                                  {L"状态提示", L"\uE946"},
                                                                  {L"高级控件", L"\uE790"}});
        auto& pages = Add<Element>(*this);
        for (auto build : {BuildInputs, BuildCards, BuildMessages, BuildAdvanced})
        {
            auto& scroll = Add<ScrollViewer>(pages);
            build(Add<StackPanel>(scroll, Orientation::Vertical, kInset));
            scroll.SetVisible(pages.Children().size() == 1);
        }
        nav.SetAccessibleName(L"控件分类");
        nav.onChanged = [&pages](size_t index) {
            size_t i = 0;
            for (const auto& page : pages.Children())
                page->SetVisible(i++ == index);
        };
    }

  private:
    Size OnMeasure(Size available) override
    {
        Children()[0]->Measure({kSidebar - kSection, available.height});
        Children()[1]->Measure({std::max(0.0f, available.width - kSidebar - 2 * kSection),
                                std::max(0.0f, available.height - 2 * kSection)});
        return available;
    }
    void OnArrange(Rect rect) override
    {
        const auto height = std::max(0.0f, rect.height - 2 * kSection);
        Children()[0]->Arrange({rect.x + kPadding, rect.y + kSection, kSidebar - kSection, height});
        Children()[1]->Arrange({rect.x + kSidebar + kSection, rect.y + kSection,
                                std::max(0.0f, rect.width - kSidebar - 2 * kSection), height});
    }
    void OnRender(Canvas& canvas, const Theme& theme) override
    {
        const auto rect = Bounds();
        canvas.Rounded({rect.x + kSidebar, rect.y, rect.width - kSidebar, rect.height}, kCardRadius,
                       theme.cardBackground, theme.cardBorder, kStroke);
    }
};
} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int command)
try
{
    using namespace gp::ui::framework::metrics;
    gp::ui::framework::AppWindow window;
    if (FAILED(window.Create(L"GlassPill · 控件展示", {kPageWidth, kPageHeight})) ||
        FAILED(window.SetContent(std::make_unique<Gallery>())) || FAILED(window.Show(command)))
        return 1;
    return window.RunMessageLoop().ValueOr(1);
}
catch (...)
{
    return 1;
}
