#pragma once

// 同类 Shell/任务栏美化软件冲突检测：集中维护模块与进程规则表，仅做只读检测与上报，绝不干扰或终止其他软件。

#include <gp/base/core/win32.h>
#include <gp/contracts/ipc/shared_state.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gp::apps::host
{

/// 命中的单个冲突软件条目（按冲突标志去重，每种软件仅保留一条代表性证据）。
struct DetectedConflict
{
    uint32_t flag = contracts::ipc::kConflictNone;
    std::wstring displayName;
    std::wstring evidence;
};

/// 一次冲突扫描的聚合结果。
struct ConflictScanResult
{
    uint32_t flags = contracts::ipc::kConflictNone;
    std::vector<DetectedConflict> conflicts;
};

/// 纯函数规则求值：根据传入的 explorer 已加载模块路径列表与当前运行进程名列表，匹配集中维护的冲突规则表。
/// windowsDirectory 为系统 Windows 目录路径（如 L"C:\\Windows"），用于区分系统原版 dxgi.dll 与外部代理副本。
/// 永不访问系统进程，专供单元测试与实时检测共用；永不抛异常。
[[nodiscard]] ConflictScanResult EvaluateConflicts(std::span<const std::wstring_view> explorerModules,
                                                   std::span<const std::wstring_view> runningProcesses,
                                                   std::wstring_view windowsDirectory) noexcept;

/// 实时检测指定 explorer 进程（可为 0，仅扫描进程表）及当前会话运行中的冲突软件。
/// 内部使用 EnumProcessModulesEx（PROCESS_QUERY_INFORMATION | PROCESS_VM_READ）与 Toolhelp32 快照，只读不修改其他软件。
[[nodiscard]] ConflictScanResult DetectLiveConflicts(DWORD explorerPid) noexcept;

/// 将冲突条目列表格式化为中文托盘提示文案：「检测到 xxx，可能与 GlassPill 的任务栏效果冲突」。
/// 列表为空时返回空字符串；永不抛异常。
[[nodiscard]] std::wstring FormatConflictWarningMessage(std::span<const DetectedConflict> conflicts) noexcept;

} // namespace gp::apps::host
