#include <gp/base/core/scope.h>
#include <gp/base/i18n/i18n.h>
#include <gp/base/log/log.h>
#include <gp/base/log/ring_buffer.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace
{

using gp::base::i18n::DefaultLocale;
using gp::base::i18n::GetString;
using gp::base::i18n::InitializeDefaultTable;
using gp::base::i18n::kResourceNameEnUS;
using gp::base::i18n::kResourceNameZhCN;
using gp::base::i18n::LanguagePreference;
using gp::base::i18n::LanguagePreferenceFromCode;
using gp::base::i18n::LoadEmbeddedResource;
using gp::base::i18n::Locale;
using gp::base::i18n::LocaleTag;
using gp::base::i18n::ResetDefaultTable;
using gp::base::i18n::ResolveLocale;
using gp::base::i18n::ResolveLocaleForLangId;
using gp::base::i18n::SetDefaultLocale;
using gp::base::i18n::StringTable;

TEST(BaseI18nTest, ResolvesAutoLanguageFromSystemLangId)
{
    // 所有 zh-* 变体均映射为 zh-CN
    EXPECT_EQ(ResolveLocaleForLangId(MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED)), Locale::ZhCN);
    EXPECT_EQ(ResolveLocaleForLangId(MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_TRADITIONAL)), Locale::ZhCN);
    EXPECT_EQ(ResolveLocaleForLangId(MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_HONGKONG)), Locale::ZhCN);
    EXPECT_EQ(ResolveLocaleForLangId(MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SINGAPORE)), Locale::ZhCN);
    EXPECT_EQ(ResolveLocaleForLangId(MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_MACAU)), Locale::ZhCN);
    EXPECT_EQ(ResolveLocaleForLangId(0x0004U), Locale::ZhCN);
    EXPECT_EQ(ResolveLocaleForLangId(0x7C04U), Locale::ZhCN);

    // 其他系统语言一律映射为 en-US
    EXPECT_EQ(ResolveLocaleForLangId(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US)), Locale::EnUS);
    EXPECT_EQ(ResolveLocaleForLangId(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_UK)), Locale::EnUS);
    EXPECT_EQ(ResolveLocaleForLangId(MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT)), Locale::EnUS);
    EXPECT_EQ(ResolveLocaleForLangId(MAKELANGID(LANG_GERMAN, SUBLANG_GERMAN)), Locale::EnUS);
    EXPECT_EQ(ResolveLocaleForLangId(MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL)), Locale::EnUS);

    // 显式偏好覆盖系统语言，Auto 跟随给定 LANGID
    const LANGID zhCnId = MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED);
    const LANGID enUsId = MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US);
    EXPECT_EQ(ResolveLocale(LanguagePreference::Auto, zhCnId), Locale::ZhCN);
    EXPECT_EQ(ResolveLocale(LanguagePreference::Auto, enUsId), Locale::EnUS);
    EXPECT_EQ(ResolveLocale(LanguagePreference::ZhCN, enUsId), Locale::ZhCN);
    EXPECT_EQ(ResolveLocale(LanguagePreference::EnUS, zhCnId), Locale::EnUS);

    // 未知整数编码回退到 Auto
    EXPECT_EQ(LanguagePreferenceFromCode(0U), LanguagePreference::Auto);
    EXPECT_EQ(LanguagePreferenceFromCode(1U), LanguagePreference::ZhCN);
    EXPECT_EQ(LanguagePreferenceFromCode(2U), LanguagePreference::EnUS);
    EXPECT_EQ(LanguagePreferenceFromCode(99U), LanguagePreference::Auto);

    EXPECT_EQ(LocaleTag(Locale::ZhCN), L"zh-CN");
    EXPECT_EQ(LocaleTag(Locale::EnUS), L"en-US");
}

TEST(BaseI18nTest, KeyLookupAndFallbackChainOrder)
{
    StringTable table;
    ASSERT_TRUE(table.LoadJson(Locale::ZhCN, R"({"settings.taskbar.effect.acrylic":"亚克力"})").Ok());
    constexpr std::string_view enJson =
        R"({"settings.taskbar.effect.acrylic":"Acrylic","settings.taskbar.effect.blur":"Blur"})";
    ASSERT_TRUE(table.LoadJson(Locale::EnUS, enJson).Ok());

    EXPECT_EQ(table.Count(Locale::ZhCN), 1U);
    EXPECT_EQ(table.Count(Locale::EnUS), 2U);
    EXPECT_TRUE(table.Contains(Locale::ZhCN, "settings.taskbar.effect.acrylic"));
    EXPECT_FALSE(table.Contains(Locale::ZhCN, "settings.taskbar.effect.blur"));
    EXPECT_TRUE(table.Contains(Locale::EnUS, "settings.taskbar.effect.blur"));

    // 1. 当前语言命中
    table.SetLocale(Locale::ZhCN);
    EXPECT_EQ(table.Get("settings.taskbar.effect.acrylic"), L"亚克力");

    // 2. zh-CN 缺失 -> 回退到 en-US
    EXPECT_EQ(table.Get("settings.taskbar.effect.blur"), L"Blur");

    // 3. 两套语言均缺失 -> 回退到键名本身
    EXPECT_EQ(table.Get("settings.taskbar.effect.nonexistent"), L"settings.taskbar.effect.nonexistent");

    // 切换为 en-US
    table.SetLocale(Locale::EnUS);
    EXPECT_EQ(table.Get("settings.taskbar.effect.acrylic"), L"Acrylic");
    EXPECT_EQ(table.Get("settings.taskbar.effect.nonexistent"), L"settings.taskbar.effect.nonexistent");
}

TEST(BaseI18nTest, RejectsInvalidOrNonFlatJsonAndPreservesExistingData)
{
    StringTable table;
    // 带 UTF-8 BOM 的合法 JSON 应正常解析
    const std::string withBom = "\xEF\xBB\xBF{\"host.tray.quit\":\"退出\"}";
    ASSERT_TRUE(table.LoadJson(Locale::ZhCN, withBom).Ok());
    table.SetLocale(Locale::ZhCN);
    EXPECT_EQ(table.Get("host.tray.quit"), L"退出");

    // 非法 JSON / 非 object / 嵌套结构 / 非字符串值均应报错，且不破坏已加载数据
    EXPECT_TRUE(table.LoadJson(Locale::ZhCN, "").Failed());
    EXPECT_TRUE(table.LoadJson(Locale::ZhCN, "{invalid").Failed());
    EXPECT_TRUE(table.LoadJson(Locale::ZhCN, "[]").Failed());
    EXPECT_TRUE(table.LoadJson(Locale::ZhCN, R"({"a":{"b":"c"}})").Failed());
    EXPECT_TRUE(table.LoadJson(Locale::ZhCN, R"({"a":123})").Failed());
    EXPECT_TRUE(table.LoadJson(Locale::ZhCN, R"({"a":null})").Failed());

    EXPECT_EQ(table.Count(Locale::ZhCN), 1U);
    EXPECT_EQ(table.Get("host.tray.quit"), L"退出");
}

TEST(BaseI18nTest, LoadsEmbeddedRcDataResourcesFromCurrentExecutable)
{
    const auto zhRaw = LoadEmbeddedResource(nullptr, kResourceNameZhCN);
    ASSERT_TRUE(zhRaw.Ok());
    EXPECT_FALSE(zhRaw.Value().empty());

    const auto enRaw = LoadEmbeddedResource(nullptr, kResourceNameEnUS);
    ASSERT_TRUE(enRaw.Ok());
    EXPECT_FALSE(enRaw.Value().empty());

    EXPECT_TRUE(LoadEmbeddedResource(nullptr, L"GP_I18N_DOES_NOT_EXIST").Failed());

    StringTable table;
    ASSERT_TRUE(table.LoadFromResources(nullptr, LanguagePreference::ZhCN).Ok());
    EXPECT_EQ(table.ActiveLocale(), Locale::ZhCN);
    EXPECT_EQ(table.Get("settings.taskbar.effect.acrylic"), L"亚克力");
    EXPECT_EQ(table.Get("host.tray.open_settings"), L"打开设置");

    table.SetLocale(Locale::EnUS);
    EXPECT_EQ(table.Get("settings.taskbar.effect.acrylic"), L"Acrylic");
    EXPECT_EQ(table.Get("host.tray.open_settings"), L"Open Settings");

    // 按指定 LANGID 切换 Auto 偏好
    table.SetLanguagePreference(LanguagePreference::Auto, MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_TRADITIONAL));
    EXPECT_EQ(table.ActiveLocale(), Locale::ZhCN);
    table.SetLanguagePreference(LanguagePreference::Auto, MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT));
    EXPECT_EQ(table.ActiveLocale(), Locale::EnUS);
}

TEST(BaseI18nTest, DefaultTableLightweightHelpersWorkForHost)
{
    ResetDefaultTable();

    ASSERT_TRUE(InitializeDefaultTable(nullptr, LanguagePreference::ZhCN).Ok());
    EXPECT_EQ(DefaultLocale(), Locale::ZhCN);
    EXPECT_EQ(GetString("host.tray.quit"), L"退出");

    SetDefaultLocale(Locale::EnUS);
    EXPECT_EQ(DefaultLocale(), Locale::EnUS);
    EXPECT_EQ(GetString("host.tray.quit"), L"Quit");

    // 重置后直接调用 GetString 应自动从当前 exe 延迟加载嵌入资源
    ResetDefaultTable();
    const std::wstring lazyValue = GetString("settings.taskbar.effect.acrylic");
    EXPECT_TRUE(lazyValue == L"亚克力" || lazyValue == L"Acrylic");

    ResetDefaultTable();
}

#if defined(_DEBUG)
TEST(BaseI18nTest, LogsMissingKeyInDebugBuild)
{
    std::error_code ec;
    const std::filesystem::path logDir = std::filesystem::temp_directory_path(ec) / L"GlassPill.I18nTest.DebugLog";
    ASSERT_FALSE(ec);
    GP_SCOPE_EXIT
    {
        gp::base::log::ShutdownLogging();
        std::error_code removeEc;
        std::filesystem::remove_all(logDir, removeEc);
    };

    gp::base::log::LogConfig cfg;
    cfg.directory = logDir.wstring();
    cfg.fileBaseName = L"i18n_test";
    cfg.minLevel = gp::base::log::LogLevel::Debug;
    cfg.debuggerOutput = false;
    gp::base::log::InitializeLogging(cfg);

    StringTable table;
    ASSERT_TRUE(table.LoadJson(Locale::ZhCN, R"({"a.b.c":"值"})").Ok());
    ASSERT_TRUE(table.LoadJson(Locale::EnUS, R"({"a.b.c":"Val","a.b.only_en":"OnlyEn"})").Ok());
    table.SetLocale(Locale::ZhCN);

    EXPECT_EQ(table.Get("a.b.only_en"), L"OnlyEn");
    EXPECT_EQ(table.Get("a.b.missing_everywhere"), L"a.b.missing_everywhere");

    gp::base::log::FlushSync();
    const auto recent = gp::base::log::SnapshotRecent();
    bool sawFallbackLog = false;
    bool sawMissingKeyLog = false;
    for (const auto& entry : recent)
    {
        if (entry.find("a.b.only_en") != std::string::npos)
        {
            sawFallbackLog = true;
        }
        if (entry.find("a.b.missing_everywhere") != std::string::npos)
        {
            sawMissingKeyLog = true;
        }
    }
    EXPECT_TRUE(sawFallbackLog);
    EXPECT_TRUE(sawMissingKeyLog);
}
#endif

} // namespace
