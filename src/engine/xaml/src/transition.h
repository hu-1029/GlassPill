#pragma once

#include <gp/engine/xaml/animation.h>
#include <gp/engine/xaml/rule.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace gp::engine::xaml::detail
{
using Ticks = std::chrono::duration<int64_t, std::ratio<1, 10000000>>;

constexpr Ticks Duration(const TransitionSpec& spec) noexcept
{
    return std::chrono::milliseconds(spec.durationMs);
}

// 布局逐帧插值与 Storyboard 的 CubicEase 使用相同的三次曲线。
constexpr double Progress(const TransitionSpec& spec, Ticks elapsed) noexcept
{
    if (!spec.durationMs)
    {
        return 1.0;
    }
    const double t =
        std::clamp(static_cast<double>(elapsed.count()) / static_cast<double>(Duration(spec).count()), 0.0, 1.0);
    const double remaining = 1.0 - t;
    switch (spec.easing)
    {
    case TransitionSpec::Easing::Decelerate:
        return 1.0 - remaining * remaining * remaining;
    case TransitionSpec::Easing::Accelerate:
        return t * t * t;
    default:
        return t;
    }
}

inline TransitionSpec ForProperty(PropertyId id, TransitionSpec spec) noexcept
{
    switch (id)
    {
    case PropertyId::Opacity:
    case PropertyId::Background:
    case PropertyId::Fill:
    case PropertyId::BorderBrush:
    case PropertyId::Width:
    case PropertyId::Margin:
    case PropertyId::CornerRadius:
        return spec;
    default:
        return {};
    }
}

template <typename T> T Interpolate(const T& from, const T& to, double t) noexcept
{
    if constexpr (requires { from.Left; })
    {
        return {std::lerp(from.Left, to.Left, t), std::lerp(from.Top, to.Top, t), std::lerp(from.Right, to.Right, t),
                std::lerp(from.Bottom, to.Bottom, t)};
    }
    else
    {
        return {std::lerp(from.TopLeft, to.TopLeft, t), std::lerp(from.TopRight, to.TopRight, t),
                std::lerp(from.BottomRight, to.BottomRight, t), std::lerp(from.BottomLeft, to.BottomLeft, t)};
    }
}
} // namespace gp::engine::xaml::detail
