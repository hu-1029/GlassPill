#include <gp/base/core/strings.h>
#include <gp/base/i18n/i18n.h>
#include <gp/base/log/log.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <nlohmann/json.hpp>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace gp::base::i18n
{

namespace
{

struct TransparentStringHash
{
    using is_transparent = void;

    [[nodiscard]] size_t operator()(std::string_view value) const noexcept
    {
        return std::hash<std::string_view>{}(value);
    }
};

using Dictionary = std::unordered_map<std::string, std::wstring, TransparentStringHash, std::equal_to<>>;

[[nodiscard]] std::string_view StripUtf8Bom(std::string_view text) noexcept
{
    if (text.size() >= 3U && static_cast<unsigned char>(text[0]) == 0xEFU &&
        static_cast<unsigned char>(text[1]) == 0xBBU && static_cast<unsigned char>(text[2]) == 0xBFU)
    {
        return text.substr(3U);
    }
    return text;
}

[[nodiscard]] HRESULT LastErrorToHResult(DWORD fallbackWin32Error) noexcept
{
    const DWORD lastError = ::GetLastError();
    return HRESULT_FROM_WIN32(lastError != ERROR_SUCCESS ? lastError : fallbackWin32Error);
}

[[nodiscard]] gp::Result<Dictionary> ParseFlatJsonDictionary(std::string_view utf8Json) noexcept
{
    try
    {
        const std::string_view body = StripUtf8Bom(utf8Json);
        if (body.empty())
        {
            return gp::Fail(E_INVALIDARG);
        }

        const nlohmann::json doc = nlohmann::json::parse(body.begin(), body.end(), nullptr, false);
        if (doc.is_discarded() || !doc.is_object())
        {
            return gp::Fail(E_INVALIDARG);
        }

        Dictionary parsed;
        parsed.reserve(doc.size());

        for (const auto& [key, val] : doc.items())
        {
            if (!val.is_string())
            {
                return gp::Fail(E_INVALIDARG);
            }

            const std::string& utf8Value = val.get_ref<const std::string&>();
            std::wstring wideValue = core::Utf8ToWide(utf8Value);
            if (!utf8Value.empty() && wideValue.empty())
            {
                return gp::Fail(E_INVALIDARG);
            }

            parsed.insert_or_assign(key, std::move(wideValue));
        }

        return gp::Ok(std::move(parsed));
    }
    catch (const std::bad_alloc&)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
    catch (...)
    {
        return gp::Fail(E_FAIL);
    }
}

struct DefaultTableState
{
    StringTable table;
    std::mutex initMutex;
    std::atomic<bool> initialized{false};
};

[[nodiscard]] DefaultTableState& GetDefaultState() noexcept
{
    static DefaultTableState state;
    return state;
}

} // namespace

struct StringTable::Impl
{
    mutable std::shared_mutex mutex;
    Dictionary zhCn;
    Dictionary enUs;
    Locale activeLocale = Locale::EnUS;

    [[nodiscard]] Dictionary& MapFor(Locale locale) noexcept
    {
        return (locale == Locale::ZhCN) ? zhCn : enUs;
    }

    [[nodiscard]] const Dictionary& MapFor(Locale locale) const noexcept
    {
        return (locale == Locale::ZhCN) ? zhCn : enUs;
    }
};

Locale ResolveLocaleForLangId(LANGID langId) noexcept
{
    return (PRIMARYLANGID(langId) == LANG_CHINESE) ? Locale::ZhCN : Locale::EnUS;
}

Locale ResolveLocale(LanguagePreference preference, LANGID systemUiLangId) noexcept
{
    switch (preference)
    {
    case LanguagePreference::ZhCN:
        return Locale::ZhCN;
    case LanguagePreference::EnUS:
        return Locale::EnUS;
    case LanguagePreference::Auto:
    default:
        return ResolveLocaleForLangId(systemUiLangId);
    }
}

Locale ResolveLocale(LanguagePreference preference) noexcept
{
    if (preference == LanguagePreference::ZhCN)
    {
        return Locale::ZhCN;
    }
    if (preference == LanguagePreference::EnUS)
    {
        return Locale::EnUS;
    }
    return ResolveLocaleForLangId(::GetUserDefaultUILanguage());
}

gp::Result<std::string_view> LoadEmbeddedResource(HMODULE module, std::wstring_view resourceName) noexcept
{
    if (resourceName.empty())
    {
        return gp::Fail(E_INVALIDARG);
    }

    try
    {
        const std::wstring name(resourceName);
        HRSRC resInfo = ::FindResourceW(module, name.c_str(), RT_RCDATA);
        if (resInfo == nullptr)
        {
            return gp::Fail(LastErrorToHResult(ERROR_RESOURCE_NAME_NOT_FOUND));
        }

        const DWORD size = ::SizeofResource(module, resInfo);
        if (size == 0U)
        {
            return gp::Fail(LastErrorToHResult(ERROR_INVALID_DATA));
        }

        HGLOBAL resHandle = ::LoadResource(module, resInfo);
        if (resHandle == nullptr)
        {
            return gp::Fail(LastErrorToHResult(ERROR_RESOURCE_DATA_NOT_FOUND));
        }

        const void* data = ::LockResource(resHandle);
        if (data == nullptr)
        {
            return gp::Fail(E_FAIL);
        }

        return gp::Ok(std::string_view(static_cast<const char*>(data), static_cast<size_t>(size)));
    }
    catch (const std::bad_alloc&)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
    catch (...)
    {
        return gp::Fail(E_FAIL);
    }
}

StringTable::StringTable() noexcept
{
    try
    {
        m_impl = std::make_unique<Impl>();
    }
    catch (...)
    {
        m_impl.reset();
    }
}

StringTable::~StringTable() = default;

StringTable::StringTable(StringTable&&) noexcept = default;

StringTable& StringTable::operator=(StringTable&&) noexcept = default;

gp::Result<void> StringTable::LoadJson(Locale locale, std::string_view utf8Json) noexcept
{
    if (!m_impl)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }

    auto parsed = ParseFlatJsonDictionary(utf8Json);
    if (parsed.Failed())
    {
        return gp::Fail(parsed.Error());
    }

    std::unique_lock lock(m_impl->mutex);
    m_impl->MapFor(locale) = std::move(parsed.Value());
    return gp::Ok();
}

gp::Result<void> StringTable::LoadFromResources(HMODULE module, LanguagePreference preference) noexcept
{
    if (!m_impl)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }

    auto loadOne = [&](Locale locale) noexcept -> gp::Result<Dictionary> {
        const auto res = LoadEmbeddedResource(module, ResourceNameForLocale(locale));
        if (res.Failed())
        {
            return gp::Fail(res.Error());
        }
        return ParseFlatJsonDictionary(res.Value());
    };

    auto enResult = loadOne(Locale::EnUS);
    auto zhResult = loadOne(Locale::ZhCN);

    // 若资源存在但 JSON 格式非法（E_INVALIDARG），立即报错，避免静默吞掉损坏的词条文件。
    if (enResult.Failed() && enResult.Error() == E_INVALIDARG)
    {
        return gp::Fail(E_INVALIDARG);
    }
    if (zhResult.Failed() && zhResult.Error() == E_INVALIDARG)
    {
        return gp::Fail(E_INVALIDARG);
    }

    if (enResult.Failed() && zhResult.Failed())
    {
        return gp::Fail(enResult.Error());
    }

    const Locale resolvedLocale = ResolveLocale(preference);
    {
        std::unique_lock lock(m_impl->mutex);
        if (enResult.Ok())
        {
            m_impl->enUs = std::move(enResult.Value());
        }
        else
        {
            GP_LOG_WARN("i18n", "embedded en-US resource unavailable: hr=0x{:08X}",
                        static_cast<uint32_t>(enResult.Error()));
        }

        if (zhResult.Ok())
        {
            m_impl->zhCn = std::move(zhResult.Value());
        }
        else
        {
            GP_LOG_WARN("i18n", "embedded zh-CN resource unavailable: hr=0x{:08X}",
                        static_cast<uint32_t>(zhResult.Error()));
        }

        m_impl->activeLocale = resolvedLocale;
    }

    return gp::Ok();
}

void StringTable::SetLocale(Locale locale) noexcept
{
    if (!m_impl)
    {
        return;
    }
    std::unique_lock lock(m_impl->mutex);
    m_impl->activeLocale = locale;
}

void StringTable::SetLanguagePreference(LanguagePreference preference) noexcept
{
    SetLocale(ResolveLocale(preference));
}

void StringTable::SetLanguagePreference(LanguagePreference preference, LANGID systemUiLangId) noexcept
{
    SetLocale(ResolveLocale(preference, systemUiLangId));
}

Locale StringTable::ActiveLocale() const noexcept
{
    if (!m_impl)
    {
        return Locale::EnUS;
    }
    std::shared_lock lock(m_impl->mutex);
    return m_impl->activeLocale;
}

std::wstring StringTable::Get(std::string_view key) const noexcept
{
    try
    {
        if (!m_impl)
        {
            return core::Utf8ToWide(key);
        }

        Locale currentLocale = Locale::EnUS;
        {
            std::shared_lock lock(m_impl->mutex);
            currentLocale = m_impl->activeLocale;

            const Dictionary& primary = m_impl->MapFor(currentLocale);
            if (const auto it = primary.find(key); it != primary.end())
            {
                return it->second;
            }

            if (currentLocale != Locale::EnUS)
            {
                if (const auto fallbackIt = m_impl->enUs.find(key); fallbackIt != m_impl->enUs.end())
                {
#if defined(_DEBUG)
                    GP_LOG_WARN("i18n", "missing key '{}' in locale 'zh-CN', falling back to 'en-US'", key);
#endif
                    return fallbackIt->second;
                }
            }
        }

#if defined(_DEBUG)
        const std::string_view activeTag = (currentLocale == Locale::ZhCN) ? "zh-CN" : "en-US";
        GP_LOG_WARN("i18n", "missing key '{}' in locale '{}' (and en-US fallback), returning key", key, activeTag);
#else
        (void)currentLocale;
#endif
        return core::Utf8ToWide(key);
    }
    catch (...)
    {
        return {};
    }
}

bool StringTable::Contains(Locale locale, std::string_view key) const noexcept
{
    if (!m_impl)
    {
        return false;
    }
    std::shared_lock lock(m_impl->mutex);
    const Dictionary& map = m_impl->MapFor(locale);
    return map.find(key) != map.end();
}

size_t StringTable::Count(Locale locale) const noexcept
{
    if (!m_impl)
    {
        return 0U;
    }
    std::shared_lock lock(m_impl->mutex);
    return m_impl->MapFor(locale).size();
}

void StringTable::Clear() noexcept
{
    if (!m_impl)
    {
        return;
    }
    std::unique_lock lock(m_impl->mutex);
    m_impl->zhCn.clear();
    m_impl->enUs.clear();
    m_impl->activeLocale = Locale::EnUS;
}

gp::Result<void> InitializeDefaultTable(HMODULE module, LanguagePreference preference) noexcept
{
    DefaultTableState& state = GetDefaultState();
    std::lock_guard lock(state.initMutex);
    const auto res = state.table.LoadFromResources(module, preference);
    if (res.Ok())
    {
        state.initialized.store(true, std::memory_order_release);
    }
    return res;
}

void SetDefaultLocale(Locale locale) noexcept
{
    GetDefaultState().table.SetLocale(locale);
}

void SetDefaultLanguagePreference(LanguagePreference preference) noexcept
{
    GetDefaultState().table.SetLanguagePreference(preference);
}

Locale DefaultLocale() noexcept
{
    return GetDefaultState().table.ActiveLocale();
}

std::wstring GetString(std::string_view key) noexcept
{
    DefaultTableState& state = GetDefaultState();
    if (!state.initialized.load(std::memory_order_acquire))
    {
        std::lock_guard lock(state.initMutex);
        if (!state.initialized.load(std::memory_order_relaxed))
        {
            // 仅依赖 base 的调用方（如宿主）可直接调用 GetString，首次访问时自动尝试加载当前 exe 嵌入资源。
            (void)state.table.LoadFromResources(nullptr, LanguagePreference::Auto);
            state.initialized.store(true, std::memory_order_release);
        }
    }
    return state.table.Get(key);
}

void ResetDefaultTable() noexcept
{
    DefaultTableState& state = GetDefaultState();
    std::lock_guard lock(state.initMutex);
    state.table.Clear();
    state.initialized.store(false, std::memory_order_release);
}

} // namespace gp::base::i18n
