#pragma once

// 设置中心命令行参数解析（支持 --selftest / /selftest 无人值守自检模式）。

namespace gp::apps::settings
{

struct SettingsCliOptions
{
    bool selfTest = false;
};

/// 解析 wWinMain 传入的参数列表；未知参数静默忽略，永不抛异常。
[[nodiscard]] SettingsCliOptions ParseSettingsCommandLine(int argc, const wchar_t* const* argv) noexcept;

} // namespace gp::apps::settings
