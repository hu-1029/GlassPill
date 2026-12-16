#pragma once

// 任务栏 Shell 状态到目标形态与材质效果的状态机（纯逻辑，不直接调用系统 API）。

#include <gp/base/core/noncopyable.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/engine/dwm/effect.h>
#include <gp/engine/shell/shell_state.h>

#include "settings_model.h"

#include <vector>

namespace gp::features::taskbar_transparency
{

/// 开始菜单或搜索打开时，是否同时让主屏与所在显示器按 StartOpen 处理（默认 false，仅影响所在显示器）。
inline constexpr bool kPropagateStartSearchToPrimary = false;

/// 胶囊形态在 ExpandToFullOnMaximize 开启时，打开开始菜单或搜索是否一并展开为全宽（默认 false，仅最大化展开）。
inline constexpr bool kExpandToFullOnStartOrSearch = false;

/// 状态机策略开关（支持单元测试与后续实机校准按需覆盖默认常量）。
struct StateMachineOptions
{
    bool propagateStartSearchToPrimary = kPropagateStartSearchToPrimary;
    bool expandToFullOnStartOrSearch = kExpandToFullOnStartOrSearch;

    [[nodiscard]] constexpr bool operator==(const StateMachineOptions&) const noexcept = default;
};

/// 单个显示器的有效外观变化记录（仅在形态或材质确实发生变化时产出）。
struct AppearanceChange
{
    HMONITOR monitor = nullptr;
    contracts::settings::TaskbarShape fromShape = contracts::settings::TaskbarShape::FullWidth;
    contracts::settings::TaskbarShape toShape = contracts::settings::TaskbarShape::FullWidth;
    engine::dwm::WindowEffect fromEffect{};
    engine::dwm::WindowEffect toEffect{};

    [[nodiscard]] constexpr bool operator==(const AppearanceChange&) const noexcept = default;
};

/// 状态机当前记录的单个显示器运行状态与已生效外观快照。
struct MonitorAppearance
{
    HMONITOR monitor = nullptr;
    contracts::settings::TaskbarState state = contracts::settings::TaskbarState::Desktop;
    contracts::settings::TaskbarShape shape = contracts::settings::TaskbarShape::FullWidth;
    engine::dwm::WindowEffect effect{};
    bool fullscreen = false;

    [[nodiscard]] constexpr bool operator==(const MonitorAppearance&) const noexcept = default;
};

/// 按优先级（StartOpen > SearchOpen > TaskViewOpen > Maximized > Desktop）决议单个显示器的任务栏状态。
[[nodiscard]] contracts::settings::TaskbarState ResolveState(const engine::shell::MonitorShellState& state) noexcept;

/// 查询指定状态最终生效的窗口材质效果；Override 为 false 时自动继承 Desktop 效果。
[[nodiscard]] engine::dwm::WindowEffect EffectFor(contracts::settings::TaskbarState state,
                                                  const TransparencySettings& settings) noexcept;

/// 计算指定状态下最终生效的任务栏形态：
/// - 用户选择 FullWidth 时始终返回 FullWidth；
/// - 胶囊形态下若 ExpandToFullOnMaximize 开启，则在 Maximized（及可选的 StartOpen/SearchOpen）时自动展开为 FullWidth；
/// - 否则保持用户选定的胶囊形态。
[[nodiscard]] contracts::settings::TaskbarShape EffectiveShapeFor(
    contracts::settings::TaskbarState state, const TransparencySettings& settings,
    bool expandOnStartOrSearch = kExpandToFullOnStartOrSearch) noexcept;

/// 根据多显示器 Shell 状态与用户设置计算增量外观变化的纯逻辑状态机。
class TransparencyStateMachine final : private base::core::NonMovable
{
  public:
    explicit TransparencyStateMachine(StateMachineOptions options = {}) noexcept;
    explicit TransparencyStateMachine(const TransparencySettings& settings, StateMachineOptions options = {}) noexcept;
    ~TransparencyStateMachine() noexcept = default;

    /// 以初始设置启动或重置状态机，清空历史显示器快照。
    void Start(const TransparencySettings& settings) noexcept;

    /// 清空运行期状态与显示器快照（幂等，永不抛异常）。
    void Stop() noexcept;

    /// 输入最新 Shell 状态快照，仅返回形态或材质真正发生变化的显示器列表。
    /// 当显示器存在全屏窗口时跳过切换，不产生变化记录。
    [[nodiscard]] std::vector<AppearanceChange> OnShellStateChanged(const engine::shell::ShellState& shellState,
                                                                    HMONITOR primaryMonitor = nullptr);

    /// 输入最新设置快照，基于已记录的各显示器 Shell 状态重新计算并返回真正变化的显示器列表。
    [[nodiscard]] std::vector<AppearanceChange> OnSettingsChanged(const TransparencySettings& settings);

    [[nodiscard]] const TransparencySettings& Settings() const noexcept
    {
        return m_settings;
    }

    [[nodiscard]] const StateMachineOptions& Options() const noexcept
    {
        return m_options;
    }

    [[nodiscard]] bool IsStarted() const noexcept
    {
        return m_started;
    }

    /// 返回当前已跟踪显示器的最新状态与已生效外观快照（供启动首帧与结构设置变更同步）。
    [[nodiscard]] std::vector<MonitorAppearance> CurrentAppearances() const;

  private:
    struct MonitorEntry
    {
        HMONITOR monitor = nullptr;
        engine::shell::MonitorShellState shellState{};
        contracts::settings::TaskbarState resolvedState = contracts::settings::TaskbarState::Desktop;
        contracts::settings::TaskbarShape appliedShape = contracts::settings::TaskbarShape::FullWidth;
        engine::dwm::WindowEffect appliedEffect{};
    };

    [[nodiscard]] std::vector<AppearanceChange> Evaluate();

    StateMachineOptions m_options{};
    TransparencySettings m_settings{};
    std::vector<MonitorEntry> m_monitors;
    HMONITOR m_primaryMonitor = nullptr;
    bool m_started = false;
};

} // namespace gp::features::taskbar_transparency
