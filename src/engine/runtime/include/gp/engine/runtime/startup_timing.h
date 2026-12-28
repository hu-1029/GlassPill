#pragma once

#include <cstdint>

namespace gp::engine::runtime
{
// 每次启动单独记录。窗口已可见和收到显示通知有不同的观测误差。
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
    Reinstall,
    Count
};

/// 首次命中才采样。入口和激活钩子只保存计数，交给引擎 STA 补写日志。
void MarkStartup(StartupEvent event, int64_t ticks = 0) noexcept;
void FlushStartupTiming() noexcept;
/// 同一份驻留 DLL 完成独立卸载后再次激活，建立新的计时起点，不伪造 DLL_PROCESS_ATTACH。
void BeginReinstallTiming() noexcept;
} // namespace gp::engine::runtime
