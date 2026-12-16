#pragma once

// 宿主开机自启服务：基于 Task Scheduler 2.0 COM 接口管理当前用户登录触发的计划任务（无需管理员权限）。

#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace gp::services::autostart
{

/// 计划任务默认子文件夹路径（位于计划任务根文件夹 \ 之下）。
inline constexpr wchar_t kDefaultTaskFolder[] = L"\\GlassPill";

/// 计划任务目标位置配置：默认使用 \GlassPill 文件夹与 L"GlassPill Host (<用户 SID>)" 任务名。
/// 单元测试可通过此参数注入独立任务名或测试子文件夹，避免影响当前用户的真实自启任务。
struct TaskTarget
{
    /// 计划任务子文件夹路径；为空时默认使用 kDefaultTaskFolder（\GlassPill）。
    std::wstring_view folderPath{};
    /// 计划任务名称；为空时默认生成 L"GlassPill Host (<当前用户 SID>)"。
    std::wstring_view taskName{};
};

/// 宿主开机自启配置参数。
struct AutostartOptions
{
    /// 宿主可执行文件完整路径（如 GlassPill.exe）。
    std::wstring exePath;
    /// 开机自启时传递给宿主的命令行参数。
    std::wstring arguments = L"/autostart";
    /// 登录后延迟启动秒数（0 表示不延迟，正整数按 ISO 8601 格式化为 PT<N>S）。
    uint32_t delaySeconds = 0U;
};

/// 为当前用户创建或更新登录开机自启计划任务（幂等，无需管理员权限）。
/// 任务配置为：ILogonTrigger（仅当前用户，可选 Delay）、TASK_LOGON_INTERACTIVE_TOKEN + TASK_RUNLEVEL_LUA、
/// 电池模式下允许运行且不中断、不在空闲结束时停止、ExecutionTimeLimit = PT0S、MultipleInstances = IgnoreNew。
/// 失败行为：exePath 为空或仅含空白返回 E_INVALIDARG；COM 或计划任务服务失败返回对应 HRESULT；永不抛异常。
[[nodiscard]] HRESULT EnableAutostart(const AutostartOptions& options, const TaskTarget& target = {}) noexcept;

/// 删除当前用户的开机自启计划任务（幂等，无需管理员权限）。
/// 目标文件夹或任务不存在时视为已禁用并返回 S_OK；其余系统错误返回对应 HRESULT；永不抛异常。
[[nodiscard]] HRESULT DisableAutostart(const TaskTarget& target = {}) noexcept;

/// 查询当前用户的开机自启计划任务是否已启用且执行路径与 expectedExePath 匹配（规范化后忽略大小写比较）。
/// 任务或文件夹不存在、任务被禁用或执行路径不匹配时返回 Ok(false)。
/// 失败行为：expectedExePath 为空或仅含空白返回 E_INVALIDARG；其余系统错误返回对应 HRESULT；永不抛异常。
[[nodiscard]] gp::Result<bool> IsAutostartEnabled(std::wstring_view expectedExePath,
                                                  const TaskTarget& target = {}) noexcept;

} // namespace gp::services::autostart
