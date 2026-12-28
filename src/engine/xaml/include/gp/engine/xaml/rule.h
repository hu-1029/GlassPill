#pragma once

#include <gp/base/config/value.h>

#include <cstdint>
#include <span>
#include <string_view>
#include <variant>

namespace gp::engine::xaml
{
enum class PropertyId
{
    Opacity,
    Visibility,
    Fill,
    Background,
    BorderBrush,
    BorderThickness,
    CornerRadius,
    Margin,
    Padding,
    Width,
    Height,
    HorizontalAlignment
};

struct Thickness
{
    double left = 0;
    double top = 0;
    double right = 0;
    double bottom = 0;
};

struct CornerRadius
{
    double topLeft = 0;
    double topRight = 0;
    double bottomRight = 0;
    double bottomLeft = 0;
};

struct HostBackdropAcrylicSpec
{
    base::config::Color tint;
    double tintOpacity;
    double luminosityOpacity;
};

/// Visibility 使用 bool（true 为可见），HorizontalAlignment 使用系统枚举的整数值。
using PropertyValue =
    std::variant<double, bool, base::config::Color, HostBackdropAcrylicSpec, Thickness, CornerRadius, int32_t>;

struct PropertyAction
{
    PropertyId property;
    PropertyValue value;
};

struct ElementRule
{
    // 仅在所属 UI 线程成功提交属性后通知。回调随写入复制，不能借用规则或功能实例。
    using WriteObserver = void (*)(PropertyId, const PropertyValue&) noexcept;
    std::wstring_view id;
    std::wstring_view selector;
    uint32_t minBuild = 0;
    uint32_t maxBuild = 0; // 两端均包含，零表示没有该方向的限制。
    std::span<const PropertyAction> actions;
    WriteObserver onWritten = nullptr;
    // 在规则锁内首次匹配某个元素时采样，不得阻塞或重入规则引擎。
    using MatchObserver = void (*)() noexcept;
    MatchObserver onMatched = nullptr;
};
} // namespace gp::engine::xaml
