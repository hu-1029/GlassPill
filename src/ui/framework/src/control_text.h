#pragma once

#include <gp/ui/framework/element.h>
#include <gp/ui/framework/i18n.h>

#include <utility>

namespace gp::ui::framework
{
// 控件可脱离设置中心使用。没有加载资源时保留内置文案，正常查询仍遵循当前语言、英文的回退顺序。
struct ControlText
{
    std::string_view key;
    std::wstring_view fallback;

    std::wstring_view Resolve(std::wstring& storage) const noexcept
    {
        const auto& table = I18n::Global().m_table;
        if (!table.Contains(table.ActiveLocale(), key) && !table.Contains(Locale::EnUS, key))
            return fallback;
        auto text = table.Get(key);
        if (text.empty())
            return fallback;
        if (storage != text)
            storage = std::move(text);
        return storage;
    }

    void Bind(Element& element) const
    {
        element.m_defaultName = this;
    }
};

namespace labels
{
inline constexpr ControlText kTitle{"ui.color_picker.title", L"选择颜色"};
inline constexpr ControlText kHue{"ui.color_picker.hue", L"色相"};
inline constexpr ControlText kSaturation{"ui.color_picker.saturation", L"饱和度"};
inline constexpr ControlText kBrightness{"ui.color_picker.brightness", L"明度"};
inline constexpr ControlText kAlpha{"ui.color_picker.alpha", L"Alpha"};
inline constexpr ControlText kDone{"ui.color_picker.done", L"完成"};
inline constexpr ControlText kRecent{"ui.color_picker.recent", L"最近使用"};
inline constexpr ControlText kNoRecent{"ui.color_picker.no_recent", L"暂无最近使用的颜色"};
inline constexpr ControlText kName{"ui.color_picker.name", L"颜色"};
inline constexpr ControlText kEffectPreview{"ui.accessibility.effect_preview", L"任务栏效果预览"};
inline constexpr ControlText kSlider{"ui.accessibility.slider", L"滑块"};
inline constexpr ControlText kNumberBox{"ui.accessibility.number_box", L"数值"};
inline constexpr ControlText kCheckBox{"ui.accessibility.check_box", L"复选框"};
inline constexpr ControlText kToggleSwitch{"ui.accessibility.toggle_switch", L"开关"};
inline constexpr ControlText kComboBox{"ui.accessibility.combo_box", L"下拉列表"};
inline constexpr ControlText kRadioButtons{"ui.accessibility.radio_buttons", L"选项"};
} // namespace labels
} // namespace gp::ui::framework
