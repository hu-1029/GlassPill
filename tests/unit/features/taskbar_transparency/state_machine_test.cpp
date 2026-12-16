#include <gp/base/config/value.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/engine/dwm/effect.h>
#include <gp/engine/shell/shell_state.h>

#include "settings_model.h"
#include "state_machine.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

namespace
{

using gp::base::config::ColorFromArgb;
using gp::contracts::settings::TaskbarEffect;
using gp::contracts::settings::TaskbarShape;
using gp::contracts::settings::TaskbarState;
using gp::engine::dwm::WindowEffect;
using gp::engine::shell::MonitorShellState;
using gp::engine::shell::ShellState;
using gp::features::taskbar_transparency::AppearanceChange;
using gp::features::taskbar_transparency::EffectFor;
using gp::features::taskbar_transparency::EffectiveShapeFor;
using gp::features::taskbar_transparency::ResolveState;
using gp::features::taskbar_transparency::StateMachineOptions;
using gp::features::taskbar_transparency::StateSettings;
using gp::features::taskbar_transparency::TransparencySettings;
using gp::features::taskbar_transparency::TransparencyStateMachine;

constexpr WindowEffect kNativeEffect{TaskbarEffect::SystemDefault, {}};
constexpr WindowEffect kDesktopEffect{TaskbarEffect::Transparent, ColorFromArgb(0x00000000U)};
constexpr WindowEffect kMaximizedEffect{TaskbarEffect::Acrylic, ColorFromArgb(0xCC202020U)};
constexpr WindowEffect kStartEffect{TaskbarEffect::SolidColor, ColorFromArgb(0xFF102030U)};
constexpr WindowEffect kSearchEffect{TaskbarEffect::Blur, ColorFromArgb(0x88405060U)};
constexpr WindowEffect kTaskViewEffect{TaskbarEffect::Acrylic, ColorFromArgb(0xAA708090U)};

HMONITOR FakeMonitor(uintptr_t id) noexcept
{
    return reinterpret_cast<HMONITOR>(id);
}

TransparencySettings MakeBaseSettings(TaskbarShape shape = TaskbarShape::FullWidth, bool expandOnMaximize = true)
{
    TransparencySettings settings{};
    settings.enabled = true;
    settings.shape = shape;
    settings.expandToFullOnMaximize = expandOnMaximize;
    settings.states[static_cast<size_t>(TaskbarState::Desktop)] = StateSettings{true, kDesktopEffect};
    settings.states[static_cast<size_t>(TaskbarState::Maximized)] = StateSettings{true, kMaximizedEffect};
    settings.states[static_cast<size_t>(TaskbarState::StartOpen)] = StateSettings{false, kStartEffect};
    settings.states[static_cast<size_t>(TaskbarState::SearchOpen)] = StateSettings{false, kSearchEffect};
    settings.states[static_cast<size_t>(TaskbarState::TaskViewOpen)] = StateSettings{false, kTaskViewEffect};
    return settings;
}

TEST(TaskbarStateMachineTest, ResolveStateCoversAllSixteenPriorityCombinations)
{
    // 穷举 startOpen / searchOpen / taskViewOpen / hasMaximizedWindow 全部 16 种组合。
    for (uint32_t mask = 0U; mask < 16U; ++mask)
    {
        MonitorShellState state{};
        state.monitor = FakeMonitor(1U);
        state.startOpen = (mask & 1U) != 0U;
        state.searchOpen = (mask & 2U) != 0U;
        state.taskViewOpen = (mask & 4U) != 0U;
        state.hasMaximizedWindow = (mask & 8U) != 0U;

        TaskbarState expected = TaskbarState::Desktop;
        if (state.startOpen)
        {
            expected = TaskbarState::StartOpen;
        }
        else if (state.searchOpen)
        {
            expected = TaskbarState::SearchOpen;
        }
        else if (state.taskViewOpen)
        {
            expected = TaskbarState::TaskViewOpen;
        }
        else if (state.hasMaximizedWindow)
        {
            expected = TaskbarState::Maximized;
        }

        EXPECT_EQ(ResolveState(state), expected) << "mask=" << mask;

        // 全屏标志不影响纯优先级表 ResolveState 的结果（全屏冻结由状态机处理）。
        state.hasFullscreenWindow = true;
        EXPECT_EQ(ResolveState(state), expected) << "fullscreen mask=" << mask;
    }
}

TEST(TaskbarStateMachineTest, EffectForInheritsDesktopWhenOverrideDisabled)
{
    TransparencySettings settings = MakeBaseSettings();

    // Desktop 即使 overrideEnabled 为 false 也始终返回自身效果。
    settings.states[static_cast<size_t>(TaskbarState::Desktop)].overrideEnabled = false;
    EXPECT_EQ(EffectFor(TaskbarState::Desktop, settings), kDesktopEffect);

    // Maximized 开启覆盖 -> 使用自身效果。
    EXPECT_EQ(EffectFor(TaskbarState::Maximized, settings), kMaximizedEffect);

    // StartOpen / SearchOpen / TaskViewOpen 未开启覆盖 -> 继承 Desktop 效果，忽略内部残留值。
    EXPECT_EQ(EffectFor(TaskbarState::StartOpen, settings), kDesktopEffect);
    EXPECT_EQ(EffectFor(TaskbarState::SearchOpen, settings), kDesktopEffect);
    EXPECT_EQ(EffectFor(TaskbarState::TaskViewOpen, settings), kDesktopEffect);

    // 开启对应覆盖后立即使用各自独立效果。
    settings.states[static_cast<size_t>(TaskbarState::StartOpen)].overrideEnabled = true;
    settings.states[static_cast<size_t>(TaskbarState::SearchOpen)].overrideEnabled = true;
    settings.states[static_cast<size_t>(TaskbarState::TaskViewOpen)].overrideEnabled = true;
    EXPECT_EQ(EffectFor(TaskbarState::StartOpen, settings), kStartEffect);
    EXPECT_EQ(EffectFor(TaskbarState::SearchOpen, settings), kSearchEffect);
    EXPECT_EQ(EffectFor(TaskbarState::TaskViewOpen, settings), kTaskViewEffect);

    // 越界状态安全回退至 Desktop 效果。
    EXPECT_EQ(EffectFor(static_cast<TaskbarState>(99U), settings), kDesktopEffect);
}

TEST(TaskbarStateMachineTest, EffectiveShapeRespectsUserShapeAndExpandOnMaximize)
{
    constexpr std::array<TaskbarState, 5> kAllStates = {
        TaskbarState::Desktop,
        TaskbarState::Maximized,
        TaskbarState::StartOpen,
        TaskbarState::SearchOpen,
        TaskbarState::TaskViewOpen,
    };

    // FullWidth 模式下所有状态恒为 FullWidth。
    const TransparencySettings fullWidth = MakeBaseSettings(TaskbarShape::FullWidth, true);
    for (const TaskbarState state : kAllStates)
    {
        EXPECT_EQ(EffectiveShapeFor(state, fullWidth, false), TaskbarShape::FullWidth);
        EXPECT_EQ(EffectiveShapeFor(state, fullWidth, true), TaskbarShape::FullWidth);
    }

    // 两种胶囊形态：ExpandToFullOnMaximize == true 时 Maximized 展开为 FullWidth。
    for (const TaskbarShape capsuleShape : {TaskbarShape::CapsuleDock, TaskbarShape::SegmentedCapsule})
    {
        const TransparencySettings autoExpand = MakeBaseSettings(capsuleShape, true);
        EXPECT_EQ(EffectiveShapeFor(TaskbarState::Desktop, autoExpand), capsuleShape);
        EXPECT_EQ(EffectiveShapeFor(TaskbarState::TaskViewOpen, autoExpand), capsuleShape);
        EXPECT_EQ(EffectiveShapeFor(TaskbarState::Maximized, autoExpand), TaskbarShape::FullWidth);

        // 默认不因 StartOpen/SearchOpen 展开；开启可选开关后展开为 FullWidth。
        EXPECT_EQ(EffectiveShapeFor(TaskbarState::StartOpen, autoExpand, false), capsuleShape);
        EXPECT_EQ(EffectiveShapeFor(TaskbarState::SearchOpen, autoExpand, false), capsuleShape);
        EXPECT_EQ(EffectiveShapeFor(TaskbarState::StartOpen, autoExpand, true), TaskbarShape::FullWidth);
        EXPECT_EQ(EffectiveShapeFor(TaskbarState::SearchOpen, autoExpand, true), TaskbarShape::FullWidth);

        // ExpandToFullOnMaximize == false 时始终保持用户选定的胶囊形态。
        const TransparencySettings fixedCapsule = MakeBaseSettings(capsuleShape, false);
        for (const TaskbarState state : kAllStates)
        {
            EXPECT_EQ(EffectiveShapeFor(state, fixedCapsule, false), capsuleShape);
            EXPECT_EQ(EffectiveShapeFor(state, fixedCapsule, true), capsuleShape);
        }
    }

    // 非法形态值安全回退为 FullWidth。
    TransparencySettings invalidShape = MakeBaseSettings(TaskbarShape::CapsuleDock, false);
    invalidShape.shape = static_cast<TaskbarShape>(99U);
    EXPECT_EQ(EffectiveShapeFor(TaskbarState::Desktop, invalidShape), TaskbarShape::FullWidth);
}

TEST(TaskbarStateMachineTest, MultiMonitorEmitsChangesOnlyForChangedMonitors)
{
    const HMONITOR m1 = FakeMonitor(0x101U);
    const HMONITOR m2 = FakeMonitor(0x102U);
    const HMONITOR m3 = FakeMonitor(0x103U);

    const TransparencySettings settings = MakeBaseSettings(TaskbarShape::CapsuleDock, true);
    TransparencyStateMachine sm(settings);

    // 首次快照：三台显示器从系统默认（FullWidth + SystemDefault）切入目标外观。
    ShellState state{};
    state.monitors = {
        MonitorShellState{.monitor = m1},
        MonitorShellState{.monitor = m2},
        MonitorShellState{.monitor = m3},
    };
    const auto initial = sm.OnShellStateChanged(state, m1);
    ASSERT_EQ(initial.size(), 3U);
    const AppearanceChange expectedM1{m1, TaskbarShape::FullWidth, TaskbarShape::CapsuleDock, kNativeEffect,
                                      kDesktopEffect};
    const AppearanceChange expectedM2{m2, TaskbarShape::FullWidth, TaskbarShape::CapsuleDock, kNativeEffect,
                                      kDesktopEffect};
    const AppearanceChange expectedM3{m3, TaskbarShape::FullWidth, TaskbarShape::CapsuleDock, kNativeEffect,
                                      kDesktopEffect};
    EXPECT_EQ(initial[0], expectedM1);
    EXPECT_EQ(initial[1], expectedM2);
    EXPECT_EQ(initial[2], expectedM3);

    // 重复相同快照不产生任何变化。
    EXPECT_TRUE(sm.OnShellStateChanged(state, m1).empty());

    // 仅 m2 最大化：只有 m2 从 CapsuleDock+Desktop 展开为 FullWidth+Maximized。
    state.monitors[1].hasMaximizedWindow = true;
    const auto maximizeChanges = sm.OnShellStateChanged(state, m1);
    ASSERT_EQ(maximizeChanges.size(), 1U);
    const AppearanceChange expectedMax{m2, TaskbarShape::CapsuleDock, TaskbarShape::FullWidth, kDesktopEffect,
                                       kMaximizedEffect};
    EXPECT_EQ(maximizeChanges[0], expectedMax);

    // m2 还原回桌面：只有 m2 收拢回 CapsuleDock+Desktop。
    state.monitors[1].hasMaximizedWindow = false;
    const auto restoreChanges = sm.OnShellStateChanged(state, m1);
    ASSERT_EQ(restoreChanges.size(), 1U);
    const AppearanceChange expectedRestore{m2, TaskbarShape::FullWidth, TaskbarShape::CapsuleDock, kMaximizedEffect,
                                           kDesktopEffect};
    EXPECT_EQ(restoreChanges[0], expectedRestore);

    // 拔掉 m3 后不产生变化；重新插入 m3 时仅 m3 产生初始化变化。
    state.monitors.pop_back();
    EXPECT_TRUE(sm.OnShellStateChanged(state, m1).empty());

    state.monitors.push_back(MonitorShellState{.monitor = m3, .hasMaximizedWindow = true});
    const auto replugChanges = sm.OnShellStateChanged(state, m1);
    ASSERT_EQ(replugChanges.size(), 1U);
    const AppearanceChange expectedReplug{m3, TaskbarShape::FullWidth, TaskbarShape::FullWidth, kNativeEffect,
                                          kMaximizedEffect};
    EXPECT_EQ(replugChanges[0], expectedReplug);
}

TEST(TaskbarStateMachineTest, StartAndSearchPropagationFollowsOptionFlag)
{
    const HMONITOR primary = FakeMonitor(0x201U);
    const HMONITOR secondary = FakeMonitor(0x202U);
    const HMONITOR third = FakeMonitor(0x203U);

    TransparencySettings settings = MakeBaseSettings(TaskbarShape::FullWidth, true);
    settings.states[static_cast<size_t>(TaskbarState::StartOpen)].overrideEnabled = true;
    settings.states[static_cast<size_t>(TaskbarState::SearchOpen)].overrideEnabled = true;

    // 默认选项（propagateStartSearchToPrimary == false）：副屏打开搜索仅影响副屏。
    {
        TransparencyStateMachine sm(settings);
        ShellState state{};
        state.monitors = {
            MonitorShellState{.monitor = primary},
            MonitorShellState{.monitor = secondary},
            MonitorShellState{.monitor = third},
        };
        (void)sm.OnShellStateChanged(state, primary);

        state.monitors[1].searchOpen = true;
        const auto changes = sm.OnShellStateChanged(state, primary);
        ASSERT_EQ(changes.size(), 1U);
        EXPECT_EQ(changes[0].monitor, secondary);
        EXPECT_EQ(changes[0].toEffect, kSearchEffect);
    }

    // 开启传播开关后：副屏打开搜索或开始菜单，主屏与副屏均按 StartOpen 处理，第三屏不变。
    {
        const StateMachineOptions options{.propagateStartSearchToPrimary = true};
        TransparencyStateMachine sm(settings, options);
        ShellState state{};
        state.monitors = {
            MonitorShellState{.monitor = primary},
            MonitorShellState{.monitor = secondary},
            MonitorShellState{.monitor = third},
        };
        (void)sm.OnShellStateChanged(state, primary);

        state.monitors[1].searchOpen = true;
        const auto changes = sm.OnShellStateChanged(state, primary);
        ASSERT_EQ(changes.size(), 2U);
        EXPECT_EQ(changes[0].monitor, primary);
        EXPECT_EQ(changes[0].toEffect, kStartEffect);
        EXPECT_EQ(changes[1].monitor, secondary);
        EXPECT_EQ(changes[1].toEffect, kStartEffect);
    }
}

TEST(TaskbarStateMachineTest, SettingsChangeAffectsOnlyMonitorsMatchingChangedState)
{
    const HMONITOR mDesktop = FakeMonitor(0x301U);
    const HMONITOR mMaximized = FakeMonitor(0x302U);
    const HMONITOR mStartInheriting = FakeMonitor(0x303U);

    TransparencySettings settings = MakeBaseSettings(TaskbarShape::CapsuleDock, true);
    TransparencyStateMachine sm(settings);

    ShellState state{};
    state.monitors = {
        MonitorShellState{.monitor = mDesktop},
        MonitorShellState{.monitor = mMaximized, .hasMaximizedWindow = true},
        MonitorShellState{.monitor = mStartInheriting, .startOpen = true},
    };
    (void)sm.OnShellStateChanged(state, mDesktop);

    // 修改 Maximized 颜色：仅处于 Maximized 的 mMaximized 产生变化，其余显示器不变。
    const WindowEffect updatedMaximized{TaskbarEffect::Acrylic, ColorFromArgb(0xEE112233U)};
    settings.states[static_cast<size_t>(TaskbarState::Maximized)].effect = updatedMaximized;
    const auto maxColorChanges = sm.OnSettingsChanged(settings);
    ASSERT_EQ(maxColorChanges.size(), 1U);
    const AppearanceChange expectedMaxColor{mMaximized, TaskbarShape::FullWidth, TaskbarShape::FullWidth,
                                            kMaximizedEffect, updatedMaximized};
    EXPECT_EQ(maxColorChanges[0], expectedMaxColor);

    // 修改 Desktop 效果：mDesktop 与未开启覆盖的 mStartInheriting 同步变化，mMaximized 不受影响。
    const WindowEffect updatedDesktop{TaskbarEffect::Blur, ColorFromArgb(0x66123456U)};
    settings.states[static_cast<size_t>(TaskbarState::Desktop)].effect = updatedDesktop;
    const auto desktopChanges = sm.OnSettingsChanged(settings);
    ASSERT_EQ(desktopChanges.size(), 2U);
    const AppearanceChange expectedDesktop{mDesktop, TaskbarShape::CapsuleDock, TaskbarShape::CapsuleDock,
                                           kDesktopEffect, updatedDesktop};
    const AppearanceChange expectedStart{mStartInheriting, TaskbarShape::CapsuleDock, TaskbarShape::CapsuleDock,
                                         kDesktopEffect, updatedDesktop};
    EXPECT_EQ(desktopChanges[0], expectedDesktop);
    EXPECT_EQ(desktopChanges[1], expectedStart);

    // 关闭 ExpandToFullOnMaximize：仅 mMaximized 从 FullWidth 收拢为 CapsuleDock，其余不变。
    settings.expandToFullOnMaximize = false;
    const auto shapeChanges = sm.OnSettingsChanged(settings);
    ASSERT_EQ(shapeChanges.size(), 1U);
    const AppearanceChange expectedShape{mMaximized, TaskbarShape::FullWidth, TaskbarShape::CapsuleDock,
                                         updatedMaximized, updatedMaximized};
    EXPECT_EQ(shapeChanges[0], expectedShape);
}

TEST(TaskbarStateMachineTest, FullscreenMonitorProducesNoChangesUntilExit)
{
    const HMONITOR m1 = FakeMonitor(0x401U);
    const HMONITOR m2 = FakeMonitor(0x402U);

    TransparencySettings settings = MakeBaseSettings(TaskbarShape::CapsuleDock, true);
    TransparencyStateMachine sm(settings);

    ShellState state{};
    state.monitors = {
        MonitorShellState{.monitor = m1},
        MonitorShellState{.monitor = m2},
    };
    (void)sm.OnShellStateChanged(state, m1);

    // m1 进入全屏（同时带有最大化与开始菜单标记）：不产生任何变化。
    state.monitors[0].hasFullscreenWindow = true;
    state.monitors[0].hasMaximizedWindow = true;
    state.monitors[0].startOpen = true;
    EXPECT_TRUE(sm.OnShellStateChanged(state, m1).empty());

    // 全屏期间修改 Desktop 设置：只有非全屏的 m2 变化，m1 保持冻结。
    const WindowEffect newDesktop{TaskbarEffect::SolidColor, ColorFromArgb(0xFF010203U)};
    settings.states[static_cast<size_t>(TaskbarState::Desktop)].effect = newDesktop;
    const auto duringFullscreen = sm.OnSettingsChanged(settings);
    ASSERT_EQ(duringFullscreen.size(), 1U);
    EXPECT_EQ(duringFullscreen[0].monitor, m2);
    EXPECT_EQ(duringFullscreen[0].toEffect, newDesktop);

    // m1 退出全屏回到 Desktop：一次性追平全屏期间更新的新设置。
    state.monitors[0].hasFullscreenWindow = false;
    state.monitors[0].hasMaximizedWindow = false;
    state.monitors[0].startOpen = false;
    const auto afterExit = sm.OnShellStateChanged(state, m1);
    ASSERT_EQ(afterExit.size(), 1U);
    const AppearanceChange expectedExit{m1, TaskbarShape::CapsuleDock, TaskbarShape::CapsuleDock, kDesktopEffect,
                                        newDesktop};
    EXPECT_EQ(afterExit[0], expectedExit);

    // 首次出现即全屏的新显示器不产生变化，退出全屏后才产生首次切换。
    const HMONITOR m3 = FakeMonitor(0x403U);
    state.monitors.push_back(
        MonitorShellState{.monitor = m3, .hasMaximizedWindow = true, .hasFullscreenWindow = true});
    EXPECT_TRUE(sm.OnShellStateChanged(state, m1).empty());

    state.monitors[2].hasFullscreenWindow = false;
    const auto m3Exit = sm.OnShellStateChanged(state, m1);
    ASSERT_EQ(m3Exit.size(), 1U);
    const AppearanceChange expectedM3Exit{m3, TaskbarShape::FullWidth, TaskbarShape::FullWidth, kNativeEffect,
                                          kMaximizedEffect};
    EXPECT_EQ(m3Exit[0], expectedM3Exit);
}

} // namespace
