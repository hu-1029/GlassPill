#pragma once

// 注册表路径：HKCU\Software\GlassPill\General
// 使用方：engine/safety、engine/runtime、engine/xaml、apps/loader、apps/host、
//         apps/settings（通用设置页 pages/general）
//
// 依赖铁律 R7：本文件内所有已发布设置键名、类型与枚举值一经发布即冻结，新增项只能追加。

#include <gp/base/config/setting.h>

#include <cstdint>
#include <string_view>

namespace gp::contracts::settings
{

/// 界面显示语言选项（底层值冻结，禁止重排）。
enum class UiLanguage : uint32_t
{
    Auto = 0U,
    ZhCN = 1U,
    EnUS = 2U,
};

/// 日志记录级别设置（数值 0–6 与 gp::base::log::LogLevel 一一对应，冻结禁止重排）。
enum class LogLevel : uint32_t
{
    Trace = 0U,
    Debug = 1U,
    Info = 2U,
    Warn = 3U,
    Error = 4U,
    Fatal = 5U,
    Off = 6U,
};

/// 早期加载挂入时机策略（底层值冻结，供 B07-S4 备选加载时机使用）。
enum class EarlyAttachMode : uint32_t
{
    ShellServiceObject = 0U,
    XamlHostHook = 1U,
};

/// 校验界面语言枚举是否在已定义范围内；永不失败。
[[nodiscard]] constexpr bool IsValidUiLanguage(const UiLanguage& value) noexcept
{
    return static_cast<uint32_t>(value) <= static_cast<uint32_t>(UiLanguage::EnUS);
}

/// 校验日志级别枚举是否在已定义范围内；永不失败。
[[nodiscard]] constexpr bool IsValidLogLevel(const LogLevel& value) noexcept
{
    return static_cast<uint32_t>(value) <= static_cast<uint32_t>(LogLevel::Off);
}

/// 校验早期加载时机枚举是否在已定义范围内；永不失败。
[[nodiscard]] constexpr bool IsValidEarlyAttachMode(const EarlyAttachMode& value) noexcept
{
    return static_cast<uint32_t>(value) <= static_cast<uint32_t>(EarlyAttachMode::XamlHostHook);
}

namespace general
{

/// 通用设置分区名（对应注册表子键 HKCU\Software\GlassPill\General）。
inline constexpr std::wstring_view kSection = L"General";

/// 全局总开关（关闭后所有功能停止并恢复系统默认外观）。
inline constexpr base::config::Setting<bool> kEnabled{kSection, L"Enabled", true};

/// 设置中心与托盘界面语言（默认随系统自动选择）。
inline constexpr base::config::Setting<UiLanguage> kLanguage = {
    kSection,
    L"Language",
    UiLanguage::Auto,
    &IsValidUiLanguage,
};

/// 全局最低日志输出级别（默认 Info）。
inline constexpr base::config::Setting<LogLevel> kLogLevel = {
    kSection,
    L"LogLevel",
    LogLevel::Info,
    &IsValidLogLevel,
};

/// 用户手动进入安全模式标志（为 true 时引擎启动后不加载任何功能）。
inline constexpr base::config::Setting<bool> kForceSafeMode{kSection, L"ForceSafeMode", false};

/// 早期加载挂入时机（默认 ShellServiceObject；可选 XamlHostHook 备选路径）。
inline constexpr base::config::Setting<EarlyAttachMode> kEarlyAttachMode = {
    kSection,
    L"EarlyAttachMode",
    EarlyAttachMode::ShellServiceObject,
    &IsValidEarlyAttachMode,
};

/// 是否启用宿主后台自动检查更新。
inline constexpr base::config::Setting<bool> kCheckUpdates{kSection, L"CheckUpdates", true};

/// 只有设置中心明确请求退出时才递增。引擎进入安全模式时采样，避免重放历史请求。
inline constexpr base::config::Setting<uint32_t> kSafeModeExitRequest{L"Runtime", L"SafeModeExitRequest", 0U};

} // namespace general

} // namespace gp::contracts::settings
