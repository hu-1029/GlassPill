#pragma once

#include <gp/engine/runtime/runtime.h>

#include <optional>

namespace gp::apps::loader
{
using engine::runtime::LoadPath;

enum class Reason
{
    Allowed,
    NotExplorer,
    NotShell,
    HasArguments,
    UnknownBuild,
    UnsupportedBuild,
};

// 空值代表尚无窗口。窗口已出现但 PID 查询失败时保留 0，禁止退回命令行判断。
struct GateInputs
{
    DWORD pid;
    std::optional<DWORD> shellPid;
    std::optional<DWORD> trayPid;
    PCWSTR commandLine;
    std::optional<uint32_t> build;
};

[[nodiscard]] Reason EvaluateGate(LoadPath path, const GateInputs& inputs) noexcept;
[[nodiscard]] bool ShouldActivate(LoadPath path, Reason* out) noexcept;
} // namespace gp::apps::loader
