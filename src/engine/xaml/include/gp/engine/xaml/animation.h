#pragma once

#include <cstdint>

namespace gp::engine::xaml
{
struct TransitionSpec
{
    uint32_t durationMs = 0; // 零时长也会终止已有动画。
    enum class Easing
    {
        Linear,
        Decelerate,
        Accelerate
    } easing = Easing::Decelerate;
};
} // namespace gp::engine::xaml
