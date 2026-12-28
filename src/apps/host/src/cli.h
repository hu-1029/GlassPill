#pragma once

// 宿主命令行参数解析、单实例转发映射与系统最低版本检查纯逻辑。

#include <gp/base/core/win32.h>

#include <cstdint>

namespace gp::apps::host
{

/// 宿主命令行触发的主要动作。
enum class HostCommandAction : uint32_t
{
    RunNormal = 0U,
    Register,
    Unregister,
    Inject,
    Quit,
    EnterSafeMode,
    PrepareUpgrade,
    PrepareUninstall,
    FinishUninstall,
    ExportDiagnostics,
};

/// 跨实例通过 kHostCommandMessage (wParam) 传递的控制命令。
enum class HostMessageCommand : WPARAM
{
    None = 0U,
    Quit = 1U,
    Inject = 2U,
    EnterSafeMode = 3U,
    OpenSettings = 4U,
    ReloadSettings = 5U,
    ExportDiagnostics = 6U,
};

/// 命令行解析结果。
struct CliOptions
{
    HostCommandAction action = HostCommandAction::RunNormal;
    /// 是否由开机自启（/autostart）启动；为 true 时不弹出任何交互提示。
    bool autostart = false;
    /// 仅首次安装完成时创建当前用户的登录任务，普通登录不能重新打开已关闭的自启。
    bool postInstall = false;
    /// 覆盖安装后以当前用户重启，保留原有的开机自启选择。
    bool postUpgrade = false;
    bool deferCleanup = false;
    bool purgeUserData = false;
};

/// 系统版本检查决策。
enum class SystemCheckDecision : uint32_t
{
    Continue = 0U,
    ShowErrorAndExit,
    SilentExit,
};

/// 解析宿主命令行参数（忽略 argv[0]，支持 '/' 或 '-' 前缀，不区分大小写）。
/// 未知参数会被静默忽略；永不抛异常。
[[nodiscard]] CliOptions ParseHostCommandLine(int argc, const wchar_t* const* argv) noexcept;

/// 纯函数：根据真实系统 Build 号与是否 /autostart 决定宿主启动策略。
/// Build >= contracts::ids::kMinimumBuild (22621) 返回 Continue；
/// Build 不达标时：isAutostart 为 true 返回 SilentExit，否则返回 ShowErrorAndExit。
[[nodiscard]] SystemCheckDecision EvaluateSystemRequirement(uint32_t osBuild, bool isAutostart) noexcept;

/// 当已有宿主实例运行时，根据当前命令行决定应转发给已运行实例的窗口消息命令。
[[nodiscard]] HostMessageCommand MapCliToForwardCommand(const CliOptions& options) noexcept;

} // namespace gp::apps::host
