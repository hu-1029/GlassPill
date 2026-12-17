#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/config/setting.h>
#include <gp/ui/framework/i18n.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace
{

using gp::base::config::ConfigStore;
using gp::base::config::CreateMemoryBackend;
using gp::base::config::Setting;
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

} // namespace
