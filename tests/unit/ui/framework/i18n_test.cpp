#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/config/setting.h>
#include <gp/base/core/scope.h>
#include <gp/ui/framework/controls/color_picker.h>
#include <gp/ui/framework/controls/effect_preview.h>
#include <gp/ui/framework/controls/number_box.h>
#include <gp/ui/framework/controls/slider.h>
#include <gp/ui/framework/i18n.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using gp::base::config::ConfigStore;
using gp::base::config::CreateMemoryBackend;
using gp::base::config::Setting;
namespace ui = gp::ui::framework;
using gp::ui::framework::I18n;
using gp::ui::framework::LanguagePreference;
using gp::ui::framework::Locale;
using gp::ui::framework::ReadLanguagePreference;
using gp::ui::framework::Tr;

inline constexpr Setting<uint32_t> kLanguageSetting{L"General", L"Language", 0U};

TEST(UiFrameworkI18nTest, LoadsEmbeddedResourcesAndRespondsToConfigLanguage)
{
    ConfigStore store(CreateMemoryBackend());

    // 默认未写入时 General.Language == Auto (0)
    EXPECT_EQ(ReadLanguagePreference(store), LanguagePreference::Auto);

    I18n i18n;
    std::vector<Locale> observedChanges;
    i18n.SetLocaleChangedCallback([&](Locale locale) { observedChanges.push_back(locale); });

    ASSERT_EQ(i18n.LoadFromConfig(store), S_OK);
    // Auto 模式下按系统 LANGID 推导 zh-* -> ZhCN，非中文 -> EnUS
    i18n.ApplyConfigLanguage(store, MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED));
    EXPECT_EQ(i18n.ActiveLocale(), Locale::ZhCN);
    EXPECT_EQ(i18n.Get("settings.taskbar.effect.acrylic"), L"亚克力");

    i18n.ApplyConfigLanguage(store, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US));
    EXPECT_EQ(i18n.ActiveLocale(), Locale::EnUS);
    EXPECT_EQ(i18n.Get("settings.taskbar.effect.acrylic"), L"Acrylic");

    // 显式写入 General.Language = ZhCN (1) 覆盖非中文系统语言
    ASSERT_EQ(store.Set(kLanguageSetting, 1U), S_OK);
    EXPECT_EQ(ReadLanguagePreference(store), LanguagePreference::ZhCN);
    i18n.ApplyConfigLanguage(store, MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US));
    EXPECT_EQ(i18n.ActiveLocale(), Locale::ZhCN);
    EXPECT_EQ(i18n.Get("settings.nav.general"), L"通用");

    // 显式写入 General.Language = EnUS (2) 覆盖中文系统语言
    ASSERT_EQ(store.Set(kLanguageSetting, 2U), S_OK);
    EXPECT_EQ(ReadLanguagePreference(store), LanguagePreference::EnUS);
    i18n.ApplyConfigLanguage(store, MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED));
    EXPECT_EQ(i18n.ActiveLocale(), Locale::EnUS);
    EXPECT_EQ(i18n.Get("settings.nav.general"), L"General");

    EXPECT_FALSE(observedChanges.empty());
}

TEST(UiFrameworkI18nTest, GlobalTrUsesFallbackOrder)
{
    auto& global = I18n::Global();
    global.Reset();

    ASSERT_EQ(global.LoadJson(Locale::ZhCN, R"({"settings.general.title":"通用"})"), S_OK);
    constexpr std::string_view enJson = R"({"settings.general.title":"General","settings.about.title":"About"})";
    ASSERT_EQ(global.LoadJson(Locale::EnUS, enJson), S_OK);

    global.SetLocale(Locale::ZhCN);
    EXPECT_EQ(Tr("settings.general.title"), L"通用");
    EXPECT_EQ(Tr("settings.about.title"), L"About");
    EXPECT_EQ(Tr("settings.unknown.item"), L"settings.unknown.item");

    global.Reset();
}

class LabelCanvas final : public ui::Canvas
{
  public:
    void PushClip(ui::Rect) noexcept override {}
    void PopClip() noexcept override {}
    void Fill(ui::Rect, ui::Color) noexcept override {}
    void Text(std::wstring_view, ui::Rect, float, ui::Color) override {}
    void Rounded(ui::Rect, float, ui::Color, ui::Color, float) noexcept override {}
    void Label(std::wstring_view text, ui::Rect, ui::TextStyle, ui::Color) override
    {
        labels.emplace_back(text);
    }
    std::vector<std::wstring> labels;
};

void CheckPicker(ui::ColorPicker& picker, bool english, std::wstring_view recent)
{
    ASSERT_TRUE(picker.IsOpen());
    const auto* panel = picker.Overlay();
    ASSERT_NE(panel, nullptr);
    EXPECT_EQ(picker.AccessibleName(), english ? L"Color" : L"颜色");
    EXPECT_EQ(panel->AccessibleName(), english ? L"Choose a color" : L"选择颜色");

    LabelCanvas canvas;
    picker.Render(canvas, {});
    const auto children = panel->Children();
    ASSERT_GE(children.size(), 5U);
    const std::wstring_view channels[]{english ? L"Hue" : L"色相", english ? L"Saturation" : L"饱和度",
                                       english ? L"Brightness" : L"明度", L"Alpha"};
    for (size_t i = 0; i < std::size(channels); ++i)
    {
        EXPECT_EQ(children[i]->AccessibleName(), channels[i]);
        EXPECT_NE(std::find(canvas.labels.begin(), canvas.labels.end(), channels[i]), canvas.labels.end());
    }
    const auto* done = english ? L"Done" : L"完成";
    EXPECT_EQ(children.back()->AccessibleName(), done);
    EXPECT_NE(std::find(canvas.labels.begin(), canvas.labels.end(), done), canvas.labels.end());
    EXPECT_NE(std::find(canvas.labels.begin(), canvas.labels.end(), recent), canvas.labels.end());
}

TEST(UiFrameworkI18nTest, ExistingColorPickerTracksLanguageAndPreservesExplicitNames)
{
    auto& global = I18n::Global();
    GP_SCOPE_EXIT
    {
        global.Reset();
    };
    ASSERT_EQ(global.LoadFromResources(nullptr, LanguagePreference::ZhCN), S_OK);
    ui::ColorPicker picker;
    picker.Arrange({0, 0, 360, 360});
    picker.Open();
    CheckPicker(picker, false, L"暂无最近使用的颜色");
    global.SetLocale(Locale::EnUS);
    CheckPicker(picker, true, L"No recent colors");
    picker.Close();
    picker.Open();
    CheckPicker(picker, true, L"Recent colors");
    global.SetLocale(Locale::ZhCN);
    CheckPicker(picker, false, L"最近使用");
    picker.SetAccessibleName(L"Custom color");
    global.SetLocale(Locale::EnUS);
    EXPECT_EQ(picker.AccessibleName(), L"Custom color");
}

TEST(UiFrameworkI18nTest, ControlsUseBuiltInLabelsUntilResourcesAreLoaded)
{
    auto& global = I18n::Global();
    global.Reset();
    GP_SCOPE_EXIT
    {
        global.Reset();
    };
    ui::ColorPicker picker;
    picker.Arrange({0, 0, 360, 360});
    picker.Open();
    CheckPicker(picker, false, L"暂无最近使用的颜色");
    ui::Slider slider;
    ui::NumberBox number;
    ui::EffectPreview preview;
    EXPECT_EQ(slider.AccessibleName(), L"滑块");
    EXPECT_EQ(number.AccessibleName(), L"数值");
    EXPECT_EQ(preview.AccessibleName(), L"任务栏效果预览");

    ASSERT_EQ(global.LoadFromResources(nullptr, LanguagePreference::EnUS), S_OK);
    CheckPicker(picker, true, L"No recent colors");
    EXPECT_EQ(slider.AccessibleName(), L"Slider");
    EXPECT_EQ(number.AccessibleName(), L"Number");
    EXPECT_EQ(preview.AccessibleName(), L"Taskbar effect preview");
}

} // namespace
