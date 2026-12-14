#pragma once

#include <gp/base/os/os_info.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/engine/safety/crash_guard.h>

namespace gp::engine::safety
{
struct SafeModeInputs
{
    uint32_t crashCount = 0;
    bool shiftDown = false;
    bool forceSafeMode = false;
    bool buildSupported = true;
    uint32_t threshold = kDefaultCrashThreshold;
};

struct SafeModeDecision
{
    bool active;
    contracts::ipc::SafeModeReason reason;
};

/// 启动前采样，不增加计数。读取计数失败时由调用方中止启动。
[[nodiscard]] gp::Result<SafeModeInputs> ReadSafeModeInputs(const CrashGuard& guard,
                                                            const base::config::ConfigStore& config,
                                                            const base::os::OsInfo& os) noexcept;

/// 多个条件同时满足时优先报告系统不支持，其次为崩溃循环、持久设置和临时按键。
[[nodiscard]] SafeModeDecision EvaluateSafeMode(const SafeModeInputs& inputs) noexcept;
} // namespace gp::engine::safety
