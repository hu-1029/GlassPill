#pragma once

// 设置中心多语言加载器：基于 base/i18n 与 base/config，封装资源加载、General.Language 联动与全局查询。

#include <gp/base/config/config_store.h>
#include <gp/base/core/noncopyable.h>
#include <gp/base/core/result.h>
#include <gp/base/i18n/i18n.h>

#include <functional>
#include <string>
#include <string_view>

namespace gp::ui::framework
{

using Locale = base::i18n::Locale;
using LanguagePreference = base::i18n::LanguagePreference;

/// 从 ConfigStore 读取 General.Language 配置（0=Auto, 1=ZhCN, 2=EnUS）；缺失或非法时回退 Auto。
[[nodiscard]] LanguagePreference ReadLanguagePreference(const base::config::ConfigStore& store) noexcept;

/// 界面框架多语言加载器：持有双语 StringTable，支持按配置与系统语言切换及变更回调。
class I18n : private base::core::NonCopyable
{
  public:
    using LocaleChangedCallback = std::function<void(Locale)>;

    I18n() noexcept = default;
    ~I18n() = default;

    /// 从指定模块（nullptr 表示当前进程 exe）的嵌入 RCDATA 资源加载 zh-CN 与 en-US，并按偏好设定当前语言。
    [[nodiscard]] HRESULT LoadFromResources(HMODULE module = nullptr,
                                            LanguagePreference preference = LanguagePreference::Auto) noexcept;

    /// 读取 ConfigStore 中的 General.Language 并从模块 RCDATA 资源加载双语词条。
    [[nodiscard]] HRESULT LoadFromConfig(const base::config::ConfigStore& store, HMODULE module = nullptr) noexcept;

    /// 供测试或动态场景使用：直接加载扁平 UTF-8 JSON 字符串到指定语言字典。
    [[nodiscard]] HRESULT LoadJson(Locale locale, std::string_view utf8Json) noexcept;

    /// 切换当前显示语言；若与之前语言不同且已注册回调，则触发 LocaleChangedCallback。
    void SetLocale(Locale locale) noexcept;

    /// 按语言偏好切换显示语言（Auto 时读取 GetUserDefaultUILanguage）。
    void SetLanguagePreference(LanguagePreference preference) noexcept;

    /// 按语言偏好与显式系统 UI LANGID 切换显示语言（便于离线单元测试）。
    void SetLanguagePreference(LanguagePreference preference, LANGID systemUiLangId) noexcept;

    /// 重新读取 ConfigStore 中的 General.Language 并更新当前语言（Auto 时按 systemUiLangId 推导）。
    void ApplyConfigLanguage(const base::config::ConfigStore& store) noexcept;

    /// 带显式系统 UI LANGID 的 ApplyConfigLanguage 重载，用于测试 General.Language = Auto 的自动选择行为。
    void ApplyConfigLanguage(const base::config::ConfigStore& store, LANGID systemUiLangId) noexcept;

    /// 注册语言切换回调（传空回调可取消注册）。
    void SetLocaleChangedCallback(LocaleChangedCallback callback) noexcept;

    /// 获取当前生效的显示语言。
    [[nodiscard]] Locale ActiveLocale() const noexcept;

    /// 查询词条文本；回退顺序：当前语言 -> en-US -> 键名本身（Debug 构建记录缺失日志）。
    [[nodiscard]] std::wstring Get(std::string_view key) const noexcept;

    /// 清空已加载词条与回调（供测试清理使用）。
    void Reset() noexcept;

    /// 获取设置中心进程级共享 I18n 实例。
    [[nodiscard]] static I18n& Global() noexcept;

  private:
    friend struct ControlText;
    void NotifyIfLocaleChanged(Locale previousLocale, Locale currentLocale) noexcept;

    base::i18n::StringTable m_table;
    LocaleChangedCallback m_onLocaleChanged;
};

/// 快捷翻译函数：委托给 I18n::Global().Get(key)。
[[nodiscard]] std::wstring Tr(std::string_view key) noexcept;

} // namespace gp::ui::framework
