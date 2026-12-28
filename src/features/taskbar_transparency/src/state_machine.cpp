#include "state_machine.h"

#include <algorithm>
#include <utility>

namespace gp::features::taskbar_transparency
{
namespace
{

using contracts::settings::IsValidTaskbarShape;
using contracts::settings::TaskbarShape;
using contracts::settings::TaskbarState;
using engine::dwm::WindowEffect;
using engine::shell::MonitorShellState;
using engine::shell::ShellState;

} // namespace

TaskbarState ResolveState(const MonitorShellState& state) noexcept
{
    if (state.startOpen)
    {
        return TaskbarState::StartOpen;
    }
    if (state.searchOpen)
    {
        return TaskbarState::SearchOpen;
    }
    if (state.taskViewOpen)
    {
        return TaskbarState::TaskViewOpen;
    }
    if (state.hasMaximizedWindow)
    {
        return TaskbarState::Maximized;
    }
    return TaskbarState::Desktop;
}

WindowEffect EffectFor(TaskbarState state, const TransparencySettings& settings) noexcept
{
    return settings.EffectFor(state);
}

TaskbarShape EffectiveShapeFor(TaskbarState state, const TransparencySettings& settings,
                               bool expandOnStartOrSearch) noexcept
{
    if (settings.shape == TaskbarShape::FullWidth || !IsValidTaskbarShape(settings.shape))
    {
        return TaskbarShape::FullWidth;
    }

    if (settings.expandToFullOnMaximize)
    {
        if (state == TaskbarState::Maximized)
        {
            return TaskbarShape::FullWidth;
        }
        if (expandOnStartOrSearch && (state == TaskbarState::StartOpen || state == TaskbarState::SearchOpen))
        {
            return TaskbarShape::FullWidth;
        }
    }

    return settings.shape;
}

TransparencyStateMachine::TransparencyStateMachine(StateMachineOptions options) noexcept : m_options(options) {}

TransparencyStateMachine::TransparencyStateMachine(const TransparencySettings& settings,
                                                   StateMachineOptions options) noexcept
    : m_options(options), m_settings(settings), m_started(true)
{
}

void TransparencyStateMachine::Start(const TransparencySettings& settings) noexcept
{
    m_settings = settings;
    m_monitors.clear();
    m_primaryMonitor = nullptr;
    m_started = true;
}

void TransparencyStateMachine::Stop() noexcept
{
    m_monitors.clear();
    m_primaryMonitor = nullptr;
    m_settings = {};
    m_started = false;
}

std::vector<AppearanceChange> TransparencyStateMachine::OnShellStateChanged(const ShellState& shellState,
                                                                            HMONITOR primaryMonitor)
{
    m_primaryMonitor = primaryMonitor;

    // 常规最大化和还原不改变显示器顺序，直接更新原有轨道，避免每次重建临时容器。
    if (std::ranges::equal(m_monitors, shellState.monitors, std::ranges::equal_to{}, &MonitorEntry::monitor,
                           &MonitorShellState::monitor))
    {
        for (size_t i = 0; i < m_monitors.size(); ++i)
        {
            m_monitors[i].shellState = shellState.monitors[i];
        }
        return Evaluate();
    }

    std::vector<MonitorEntry> nextMonitors;
    nextMonitors.reserve(shellState.monitors.size());

    for (const MonitorShellState& incoming : shellState.monitors)
    {
        if (incoming.monitor == nullptr)
        {
            continue;
        }

        // 同一帧快照若出现重复显示器句柄则跳过后续重复项，保持结果确定性。
        if (std::ranges::find(nextMonitors, incoming.monitor, &MonitorEntry::monitor) != nextMonitors.end())
        {
            continue;
        }

        MonitorEntry entry{};
        entry.monitor = incoming.monitor;
        entry.shellState = incoming;

        if (const auto existing = std::ranges::find(m_monitors, incoming.monitor, &MonitorEntry::monitor);
            existing != m_monitors.end())
        {
            entry.resolvedState = existing->resolvedState;
            entry.appliedShape = existing->appliedShape;
            entry.appliedEffect = existing->appliedEffect;
        }

        nextMonitors.push_back(entry);
    }

    m_monitors = std::move(nextMonitors);
    return Evaluate();
}

std::vector<AppearanceChange> TransparencyStateMachine::OnSettingsChanged(const TransparencySettings& settings)
{
    m_settings = settings;
    return Evaluate();
}

std::vector<MonitorAppearance> TransparencyStateMachine::CurrentAppearances() const
{
    std::vector<MonitorAppearance> snapshot;
    snapshot.reserve(m_monitors.size());
    for (const MonitorEntry& entry : m_monitors)
    {
        snapshot.push_back(MonitorAppearance{
            .monitor = entry.monitor,
            .state = entry.resolvedState,
            .shape = entry.appliedShape,
            .effect = entry.appliedEffect,
            .fullscreen = entry.shellState.hasFullscreenWindow,
        });
    }
    return snapshot;
}

std::vector<AppearanceChange> TransparencyStateMachine::Evaluate()
{
    bool anyStartOrSearchOpen = false;
    if (m_options.propagateStartSearchToPrimary)
    {
        anyStartOrSearchOpen = std::ranges::any_of(m_monitors, [](const MonitorEntry& entry) {
            const auto& state = entry.shellState;
            return !state.hasFullscreenWindow && (state.startOpen || state.searchOpen);
        });
    }

    std::vector<AppearanceChange> changes;
    changes.reserve(m_monitors.size());

    for (MonitorEntry& entry : m_monitors)
    {
        // 全屏窗口覆盖任务栏时保持冻结，避免无意义的视觉切换。
        if (entry.shellState.hasFullscreenWindow)
        {
            continue;
        }

        TaskbarState targetState = ResolveState(entry.shellState);
        if (m_options.propagateStartSearchToPrimary && anyStartOrSearchOpen &&
            (entry.monitor == m_primaryMonitor || entry.shellState.startOpen || entry.shellState.searchOpen))
        {
            targetState = TaskbarState::StartOpen;
        }

        const TaskbarShape targetShape =
            EffectiveShapeFor(targetState, m_settings, m_options.expandToFullOnStartOrSearch);
        const WindowEffect targetEffect = EffectFor(targetState, m_settings);

        entry.resolvedState = targetState;

        if (targetShape != entry.appliedShape || targetEffect != entry.appliedEffect)
        {
            changes.push_back(AppearanceChange{
                .monitor = entry.monitor,
                .fromShape = entry.appliedShape,
                .toShape = targetShape,
                .fromEffect = entry.appliedEffect,
                .toEffect = targetEffect,
            });
            entry.appliedShape = targetShape;
            entry.appliedEffect = targetEffect;
        }
    }

    return changes;
}

} // namespace gp::features::taskbar_transparency
