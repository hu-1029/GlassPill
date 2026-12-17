#include <gp/base/config/setting.h>
#include <gp/ui/framework/i18n.h>

#include <cstdint>
#include <utility>

namespace gp::ui::framework
{

namespace
{

// 与 contracts/settings/general.h 中的 General.Language 键保持严格一致（不引入 contracts 依赖，遵守 R1/白名单）。
inline constexpr base::config::Setting<uint32_t> kGeneralLanguageSetting{L"General", L"Language", 0U};

} // namespace

LanguagePreference ReadLanguagePreference(const base::config::ConfigStore& store) noexcept
{
    return base::i18n::LanguagePreferenceFromCode(store.Get(kGeneralLanguageSetting));
}

HRESULT I18n::LoadFromResources(HMODULE module, LanguagePreference preference) noexcept
{
    const Locale previous = m_table.ActiveLocale();
    const auto res = m_table.LoadFromResources(module, preference);
    if (res.Failed())
    {
        return res.Error();
    }
    NotifyIfLocaleChanged(previous, m_table.ActiveLocale());
    return S_OK;
}

HRESULT I18n::LoadFromConfig(const base::config::ConfigStore& store, HMODULE module) noexcept
{
    return LoadFromResources(module, ReadLanguagePreference(store));
}

HRESULT I18n::LoadJson(Locale locale, std::string_view utf8Json) noexcept
{
    const auto res = m_table.LoadJson(locale, utf8Json);
    return res.Ok() ? S_OK : res.Error();
}

void I18n::SetLocale(Locale locale) noexcept
{
    const Locale previous = m_table.ActiveLocale();
    m_table.SetLocale(locale);
    NotifyIfLocaleChanged(previous, m_table.ActiveLocale());
}

void I18n::SetLanguagePreference(LanguagePreference preference) noexcept
{
    SetLocale(base::i18n::ResolveLocale(preference));
}

void I18n::SetLanguagePreference(LanguagePreference preference, LANGID systemUiLangId) noexcept
{
    SetLocale(base::i18n::ResolveLocale(preference, systemUiLangId));
}

void I18n::ApplyConfigLanguage(const base::config::ConfigStore& store) noexcept
{
    SetLanguagePreference(ReadLanguagePreference(store));
}

void I18n::ApplyConfigLanguage(const base::config::ConfigStore& store, LANGID systemUiLangId) noexcept
{
    SetLanguagePreference(ReadLanguagePreference(store), systemUiLangId);
}

void I18n::SetLocaleChangedCallback(LocaleChangedCallback callback) noexcept
{
    m_onLocaleChanged = std::move(callback);
}

Locale I18n::ActiveLocale() const noexcept
{
    return m_table.ActiveLocale();
}

std::wstring I18n::Get(std::string_view key) const noexcept
{
    return m_table.Get(key);
}

void I18n::Reset() noexcept
{
    m_table.Clear();
    m_onLocaleChanged = nullptr;
}

I18n& I18n::Global() noexcept
{
    static I18n instance;
    return instance;
}

void I18n::NotifyIfLocaleChanged(Locale previousLocale, Locale currentLocale) noexcept
{
    if (previousLocale != currentLocale && m_onLocaleChanged)
    {
        try
        {
            m_onLocaleChanged(currentLocale);
        }
        catch (...)
        {
        }
    }
}

std::wstring Tr(std::string_view key) noexcept
{
    return I18n::Global().Get(key);
}

} // namespace gp::ui::framework
