#pragma once

#include <cstdint>

namespace gp::engine::runtime
{
// 仅用于加载器在本进程的首次启动。窗口已可见和收到显示通知有不同的观测误差。
enum class StartupEvent
{
    DllMain,
    SsoOpen,
    Initialize,
    Attach,
    HookAttach,
    BackgroundWrite,
    TrayVisible,
    TrayAlreadyVisible,
    ShellServiceObject,
    XamlHostHook,
    Injected,
    SsoFactory,
    SsoCreate,
    SsoExec,
    SsoRejected,
    SiteBound,
    AdviseBegin,
    AdviseEnd,
    FirstAdd,
    BackgroundRules,
    BackgroundMatch,
    DwmInstallBegin,
    DwmInstallEnd,
    TransparencyStart,
    TransparencySettingsReady,
    BackgroundStart,
    WindowScanBegin,
    WindowScanEnd,
    Count
};

/// 首次命中才采样。入口和激活钩子只保存计数，交给引擎 STA 补写日志。
void MarkStartup(StartupEvent event, int64_t ticks = 0) noexcept;
void FlushStartupTiming() noexcept;
} // namespace gp::engine::runtime
