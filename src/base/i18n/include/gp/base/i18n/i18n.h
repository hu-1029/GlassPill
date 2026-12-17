#pragma once

// 多语言资源底座：扁平 UTF-8 JSON 解析、嵌入 RCDATA 资源读取、系统语言自动推导与回退查询。
// 供 ui/framework（设置中心）与宿主进程（不依赖 ui）共同使用；所有公开接口均为 noexcept。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace gp::base::i18n
{

/// 已解析的具体界面显示语言（不含 Auto）。
enum class Locale : uint8_t
{
    ZhCN = 0U,
    EnUS = 1U,
};

/// 用户语言偏好选项（底层数值 0/1/2 与 contracts::settings::UiLanguage 保持一一对应）。
enum class LanguagePreference : uint32_t
{
    Auto = 0U,
    ZhCN = 1U,
    EnUS = 2U,
};

/// 由 CMake 函数 gp_embed_i18n 嵌入到 PE 映像中的 RCDATA 资源名常量。
inline constexpr std::wstring_view kResourceNameZhCN = L"GP_I18N_ZH_CN";
inline constexpr std::wstring_view kResourceNameEnUS = L"GP_I18N_EN_US";

/// 将整数编码（例如 General.Language 配置值）转换为 LanguagePreference；未知编码安全回退为 Auto。
[[nodiscard]] constexpr LanguagePreference LanguagePreferenceFromCode(uint32_t code) noexcept
{
    switch (code)
    {
    case 1U:
        return LanguagePreference::ZhCN;
    case 2U:
        return LanguagePreference::EnUS;
    default:
        return LanguagePreference::Auto;
    }
}

/// 返回语言区域对应的标准 BCP-47 标识字符串（L"zh-CN" 或 L"en-US"）。
[[nodiscard]] constexpr std::wstring_view LocaleTag(Locale locale) noexcept
{
    return (locale == Locale::ZhCN) ? L"zh-CN" : L"en-US";
}

/// 返回语言区域对应的嵌入 RCDATA 资源名（L"GP_I18N_ZH_CN" 或 L"GP_I18N_EN_US"）。
[[nodiscard]] constexpr std::wstring_view ResourceNameForLocale(Locale locale) noexcept
{
    return (locale == Locale::ZhCN) ? kResourceNameZhCN : kResourceNameEnUS;
}

/// 根据 Windows LANGID 推导实际显示语言：主语言为中文（zh-*）返回 ZhCN，其余返回 EnUS。
[[nodiscard]] Locale ResolveLocaleForLangId(LANGID langId) noexcept;

/// 根据语言偏好与给定的系统 UI LANGID 推导最终生效语言；Auto 或非法值跟随 systemUiLangId。
[[nodiscard]] Locale ResolveLocale(LanguagePreference preference, LANGID systemUiLangId) noexcept;

/// 根据语言偏好推导最终生效语言；Auto 时查询当前用户的 GetUserDefaultUILanguage()。
[[nodiscard]] Locale ResolveLocale(LanguagePreference preference) noexcept;

/// 从指定 PE 模块（nullptr 表示当前进程主 exe）读取 RCDATA 资源的只读 UTF-8 字节视图。
/// 返回的视图直接指向模块映像内的只读资源段；资源不存在或长度为 0 时返回失败 Result。
[[nodiscard]] gp::Result<std::string_view> LoadEmbeddedResource(HMODULE module,
                                                                std::wstring_view resourceName) noexcept;

/// 线程安全的多语言字符串表，维护 zh-CN 与 en-US 词条字典及缺失键回退链。
class StringTable : private gp::base::core::NonCopyable
{
  public:
    StringTable() noexcept;
    ~StringTable();

    StringTable(StringTable&&) noexcept;
    StringTable& operator=(StringTable&&) noexcept;

    /// 解析扁平 UTF-8 JSON 文本（所有值必须为字符串，支持可选 UTF-8 BOM）并写入指定语言字典。
    /// 失败行为：JSON 语法错误、根节点非 object 或含非字符串值时返回 E_INVALIDARG，原有词条保持不变。
    [[nodiscard]] gp::Result<void> LoadJson(Locale locale, std::string_view utf8Json) noexcept;

    /// 从模块嵌入的 RCDATA 资源加载 zh-CN 与 en-US 词条，并按 preference 设置当前生效语言。
    /// 失败行为：若已找到的资源解析失败则返回解析错误；若两套资源均缺失则返回对应错误码。
    [[nodiscard]] gp::Result<void> LoadFromResources(HMODULE module = nullptr,
                                                     LanguagePreference preference = LanguagePreference::Auto) noexcept;

    /// 显式切换当前生效语言。
    void SetLocale(Locale locale) noexcept;

    /// 按语言偏好切换当前生效语言（Auto 时读取 GetUserDefaultUILanguage）。
    void SetLanguagePreference(LanguagePreference preference) noexcept;

    /// 按语言偏好与指定系统 UI LANGID 切换当前生效语言（便于离线单元测试）。
    void SetLanguagePreference(LanguagePreference preference, LANGID systemUiLangId) noexcept;

    /// 获取当前生效语言区域。
    [[nodiscard]] Locale ActiveLocale() const noexcept;

    /// 查询词条文本（UTF-8 键名），返回 UTF-16 宽字符串。
    /// 回退顺序：当前语言表 -> en-US 回退表 -> 键名本身；在 Debug 构建中触发缺失回退时记录日志。
    [[nodiscard]] std::wstring Get(std::string_view key) const noexcept;

    /// 检查指定语言表中是否直接包含该键（不触发回退或日志）。
    [[nodiscard]] bool Contains(Locale locale, std::string_view key) const noexcept;

    /// 返回指定语言表当前已加载的词条总数。
    [[nodiscard]] size_t Count(Locale locale) const noexcept;

    /// 清空全部已加载词条，并将当前语言重置为默认 EnUS。
    void Clear() noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

/// 宿主等仅依赖 base 的模块使用的轻量默认词条表初始化接口：从模块 RCDATA 加载双语资源。
[[nodiscard]] gp::Result<void> InitializeDefaultTable(
    HMODULE module = nullptr, LanguagePreference preference = LanguagePreference::Auto) noexcept;

/// 切换进程级默认词条表的生效语言。
void SetDefaultLocale(Locale locale) noexcept;

/// 按语言偏好切换进程级默认词条表的生效语言。
void SetDefaultLanguagePreference(LanguagePreference preference) noexcept;

/// 返回进程级默认词条表当前生效的语言区域。
[[nodiscard]] Locale DefaultLocale() noexcept;

/// 轻量只依赖 base 的词条读取函数：首次调用且未显式初始化时自动尝试从当前 exe 的 RCDATA 延迟加载。
/// 回退顺序：当前语言 -> en-US -> 键名本身。
[[nodiscard]] std::wstring GetString(std::string_view key) noexcept;

/// 重置进程级默认词条表状态（供单元测试清理环境使用）。
void ResetDefaultTable() noexcept;

} // namespace gp::base::i18n
