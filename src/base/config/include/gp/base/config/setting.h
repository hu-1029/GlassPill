#pragma once

// 类型化设置项描述符 Setting<T> 与各支持类型的 ConfigValue 编解码适配。

#include <gp/base/config/value.h>

#include <cmath>
#include <concepts>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

namespace gp::base::config
{

/// 受 Setting<T> 支持的值类型约束：bool、int32_t、uint32_t、float、std::wstring、Color 及任意枚举类型。
template <class T>
concept SupportedSettingType =
    std::same_as<T, bool> || std::same_as<T, int32_t> || std::same_as<T, uint32_t> || std::same_as<T, float> ||
    std::same_as<T, std::wstring> || std::same_as<T, Color> || std::is_enum_v<T>;

/// 类型安全的设置项描述符。
/// section 为空时映射到后端根键；validate 返回 false 时读取会回退默认值、写入返回 E_INVALIDARG；
/// clamp 若非空则优先于 validate 执行。
template <SupportedSettingType T> struct Setting
{
    std::wstring_view section;
    std::wstring_view key;
    T defaultValue{};
    bool (*validate)(const T&) = nullptr;
    T (*clamp)(const T&) = nullptr;
};

namespace detail
{

/// 将类型化值编码为后端存储值 ConfigValue。
/// 失败行为：浮点为 NaN / Inf / 超出千分之一精度 int32 范围或内存不足时返回 std::nullopt；永不抛异常。
template <SupportedSettingType T> [[nodiscard]] std::optional<ConfigValue> EncodeSettingValue(const T& value) noexcept
{
    try
    {
        if constexpr (std::same_as<T, bool>)
        {
            return ConfigValue(value);
        }
        else if constexpr (std::same_as<T, int32_t>)
        {
            return ConfigValue(value);
        }
        else if constexpr (std::same_as<T, uint32_t>)
        {
            return ConfigValue(value);
        }
        else if constexpr (std::same_as<T, float>)
        {
            if (!std::isfinite(value))
            {
                return std::nullopt;
            }
            const double scaled = std::round(static_cast<double>(value) * 1000.0);
            constexpr double kMinInt32 = static_cast<double>((std::numeric_limits<int32_t>::min)());
            constexpr double kMaxInt32 = static_cast<double>((std::numeric_limits<int32_t>::max)());
            if (scaled < kMinInt32 || scaled > kMaxInt32)
            {
                return std::nullopt;
            }
            return ConfigValue(static_cast<uint32_t>(static_cast<int32_t>(scaled)));
        }
        else if constexpr (std::same_as<T, std::wstring>)
        {
            return ConfigValue(value);
        }
        else if constexpr (std::same_as<T, Color>)
        {
            return ConfigValue(ColorToArgb(value));
        }
        else if constexpr (std::is_enum_v<T>)
        {
            return ConfigValue(static_cast<uint32_t>(value));
        }
    }
    catch (...)
    {
        return std::nullopt;
    }
}

/// 将后端存储值 ConfigValue 解码为目标类型 T（兼容注册表 REG_DWORD 读取为 uint32_t）。
/// 失败行为：底层类型与目标类型不匹配或内存不足时返回 std::nullopt；永不抛异常。
template <SupportedSettingType T> [[nodiscard]] std::optional<T> DecodeSettingValue(const ConfigValue& raw) noexcept
{
    try
    {
        if constexpr (std::same_as<T, bool>)
        {
            if (const auto* b = std::get_if<bool>(&raw); b != nullptr)
            {
                return *b;
            }
            if (const auto* u = std::get_if<uint32_t>(&raw); u != nullptr)
            {
                return (*u != 0U);
            }
            return std::nullopt;
        }
        else if constexpr (std::same_as<T, int32_t>)
        {
            if (const auto* i = std::get_if<int32_t>(&raw); i != nullptr)
            {
                return *i;
            }
            if (const auto* u = std::get_if<uint32_t>(&raw); u != nullptr)
            {
                return static_cast<int32_t>(*u);
            }
            return std::nullopt;
        }
        else if constexpr (std::same_as<T, uint32_t>)
        {
            if (const auto* u = std::get_if<uint32_t>(&raw); u != nullptr)
            {
                return *u;
            }
            return std::nullopt;
        }
        else if constexpr (std::same_as<T, float>)
        {
            if (const auto* u = std::get_if<uint32_t>(&raw); u != nullptr)
            {
                return static_cast<float>(static_cast<int32_t>(*u)) / 1000.0F;
            }
            if (const auto* i = std::get_if<int32_t>(&raw); i != nullptr)
            {
                return static_cast<float>(*i) / 1000.0F;
            }
            return std::nullopt;
        }
        else if constexpr (std::same_as<T, std::wstring>)
        {
            if (const auto* s = std::get_if<std::wstring>(&raw); s != nullptr)
            {
                return *s;
            }
            return std::nullopt;
        }
        else if constexpr (std::same_as<T, Color>)
        {
            if (const auto* u = std::get_if<uint32_t>(&raw); u != nullptr)
            {
                return ColorFromArgb(*u);
            }
            return std::nullopt;
        }
        else if constexpr (std::is_enum_v<T>)
        {
            if (const auto* u = std::get_if<uint32_t>(&raw); u != nullptr)
            {
                return static_cast<T>(*u);
            }
            return std::nullopt;
        }
    }
    catch (...)
    {
        return std::nullopt;
    }
}

} // namespace detail

} // namespace gp::base::config
