#pragma once

#include <cstdint>
#include <memory>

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

    // 一批 UI 写入与正在运行的动画共同持有，最后一项完成或被打断时释放。
    // 释放可能发生在任意 UI 线程，持有方应将后续工作投递回引擎线程。
    std::shared_ptr<void> group{};
};
} // namespace gp::engine::xaml
