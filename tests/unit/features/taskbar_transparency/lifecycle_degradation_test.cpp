#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/core/scope.h>
#include <gp/base/os/os_info.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/contracts/settings/general.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/engine/dwm/dwm_attributes.h>
#include <gp/engine/hook/hook_registry.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/runtime/feature_context.h>
#include <gp/engine/runtime/feature_manager.h>
#include <gp/engine/runtime/service_registry.h>
#include <gp/engine/shell/shell_state.h>
#include <gp/engine/shell/taskbar_locator.h>
#include <gp/engine/xaml/rule_engine.h>
#include <gp/engine/xaml/xaml_host.h>
#include <gp/features/taskbar_transparency/factory.h>

#include "accent_controller.h"
#include "feature_layers.h"

#include <gtest/gtest.h>
#include <wil/resource.h>

#include <array>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace
{

namespace general = gp::contracts::settings::general;
namespace shell = gp::engine::shell;
namespace tb = gp::contracts::settings::taskbar_transparency;
namespace transparency = gp::features::taskbar_transparency;
namespace xaml = gp::engine::xaml;

using gp::base::config::ColorFromArgb;
using gp::base::config::ConfigStore;
using gp::base::config::CreateMemoryBackend;
using gp::base::os::OsInfo;
using gp::contracts::settings::TaskbarEffect;
using gp::contracts::settings::TaskbarShape;
using gp::engine::dwm::WindowEffect;
using gp::engine::hook::HookRegistry;
using gp::engine::hook::MakeHook;
using gp::engine::runtime::EngineThread;
using gp::engine::runtime::FeatureContext;
using gp::engine::runtime::FeatureManager;
using gp::engine::runtime::FeatureRegistration;
using gp::engine::runtime::FeatureSnapshot;
using gp::engine::runtime::FeatureStatus;
using gp::engine::runtime::IFeature;
using gp::engine::runtime::ServiceRegistry;
using transparency::AccentController;
using transparency::CapsuleMetrics;
using transparency::CreateTaskbarTransparencyFeature;
using transparency::Phase;
using transparency::TransitionExecutor;
using transparency::TransparencySettings;
using transparency::VisualTarget;
using transparency::detail::CreateTaskbarTransparencyFeatureForTest;
using transparency::detail::IDwmLayer;
using transparency::detail::IShellLayer;
using transparency::detail::IXamlLayer;

using UniqueWindow = wil::unique_any<HWND, decltype(&::DestroyWindow), ::DestroyWindow>;

constexpr char kDwmHookGroup[] = "taskbar_transparency.dwm";

volatile int g_preexistingBias = 11;
__declspec(noinline) int PreexistingTarget(int value) noexcept
{
    return value + g_preexistingBias;
}
using PreexistingFn = int(int) noexcept;
PreexistingFn* g_preexistingOriginal = PreexistingTarget;
__declspec(noinline) int PreexistingDetour(int value) noexcept
{
    return g_preexistingOriginal(value) + 1;
}

OsInfo MakeWin11OsInfo(uint32_t build = 26100U) noexcept
{
    OsInfo info{};
    info.major = 10U;
    info.build = build;
    return info;
}

struct MockHarness
{
    std::vector<std::string> events;
    HRESULT dwmStartHr = S_OK;
    HRESULT dwmDegradedHr = S_OK;
    HRESULT xamlStartHr = S_OK;
    HRESULT xamlDegradedHr = S_OK;
    HRESULT shellStartHr = S_OK;

    int dwmStartCount = 0;
    uint32_t dwmInitialTransitionMs = 0;
    uint32_t xamlInitialTransitionMs = 0;
    int xamlStartsAtProtection = 0;
    int xamlStartCount = 0;
    int shellStartCount = 0;

    std::vector<std::pair<HMONITOR, VisualTarget>> dwmApplies;
    std::vector<HMONITOR> clearRegions;

    struct XamlCall
    {
        HMONITOR monitor = nullptr;
        TaskbarShape shape = TaskbarShape::FullWidth;
        WindowEffect effect{};
        uint32_t durationMs = 0U;
        Phase phase = Phase::Normal;
    };
    std::vector<XamlCall> xamlCalls;
    std::vector<TransitionExecutor::Completion> pendingCompletions;
    std::vector<uint32_t> xamlSettingsTransitionMs;
    std::vector<uint32_t> xamlStopTransitionMs;

    shell::ShellState initialShellState{};
    HMONITOR primaryMonitor = nullptr;
    IShellLayer::Callback shellCallback;
};

class FakeDwmLayer final : public IDwmLayer
{
  public:
    explicit FakeDwmLayer(std::shared_ptr<MockHarness> harness) : m_harness(std::move(harness)) {}

    [[nodiscard]] HRESULT Start(FeatureContext& context, const TransparencySettings& settings) noexcept override
    {
        m_harness->dwmInitialTransitionMs = settings.transitionMs;
        ++m_harness->dwmStartCount;
        m_harness->xamlStartsAtProtection = 0;
        m_harness->events.push_back("dwm.start");
        if (FAILED(m_harness->dwmStartHr))
        {
            return m_harness->dwmStartHr;
        }
        m_started = true;
        if (m_harness->dwmStartHr == S_FALSE && FAILED(m_harness->dwmDegradedHr))
        {
            context.ReportStatus(FeatureStatus::Degraded, m_harness->dwmDegradedHr);
        }
        return m_harness->dwmStartHr;
    }

    [[nodiscard]] HRESULT EnableProtection() noexcept override
    {
        m_harness->xamlStartsAtProtection = m_harness->xamlStartCount;
        return FAILED(m_harness->dwmDegradedHr) ? S_FALSE : S_OK;
    }

    void Stop() noexcept override
    {
        if (m_started)
        {
            m_started = false;
            m_harness->events.push_back("dwm.stop");
        }
    }

    void OnSettingsChanged(const TransparencySettings&) noexcept override
    {
        m_harness->events.push_back("dwm.settings");
    }

    [[nodiscard]] HRESULT Apply(HMONITOR monitor, VisualTarget target) noexcept override
    {
        m_harness->dwmApplies.emplace_back(monitor, target);
        return S_OK;
    }

    [[nodiscard]] HRESULT ClearRegion(HMONITOR monitor) noexcept override
    {
        m_harness->clearRegions.push_back(monitor);
        return S_OK;
    }

    [[nodiscard]] HRESULT DegradedReason() const noexcept override
    {
        return m_harness->dwmStartHr == S_FALSE || m_harness->xamlStartsAtProtection ? m_harness->dwmDegradedHr : S_OK;
    }

  private:
    std::shared_ptr<MockHarness> m_harness;
    bool m_started = false;
};

class FakeXamlLayer final : public IXamlLayer
{
  public:
    explicit FakeXamlLayer(std::shared_ptr<MockHarness> harness) : m_harness(std::move(harness)) {}

    [[nodiscard]] HRESULT Start(FeatureContext& context, const TransparencySettings& settings) noexcept override
    {
        m_harness->xamlInitialTransitionMs = settings.transitionMs;
        ++m_harness->xamlStartCount;
        m_harness->events.push_back("xaml.start");
        if (FAILED(m_harness->xamlStartHr))
        {
            return m_harness->xamlStartHr;
        }
        m_currentTransitionMs = settings.transitionMs;
        if (m_harness->xamlStartHr == S_FALSE)
        {
            m_started = false;
            if (FAILED(m_harness->xamlDegradedHr))
            {
                context.ReportStatus(FeatureStatus::Degraded, m_harness->xamlDegradedHr);
            }
            return S_FALSE;
        }
        m_started = true;
        return S_OK;
    }

    void Stop() noexcept override
    {
        if (m_started)
        {
            m_started = false;
            m_harness->xamlStopTransitionMs.push_back(m_currentTransitionMs);
            m_harness->events.push_back("xaml.stop");
        }
    }

    void OnSettingsChanged(const TransparencySettings& settings) noexcept override
    {
        m_currentTransitionMs = settings.transitionMs;
        m_harness->xamlSettingsTransitionMs.push_back(settings.transitionMs);
        m_harness->events.push_back("xaml.settings");
    }

    void Forget(HMONITOR) noexcept override {}

    [[nodiscard]] HRESULT SetAppearance(HMONITOR monitor, TaskbarShape effectiveShape, WindowEffect effect,
                                        CapsuleMetrics, xaml::TransitionSpec transition, Phase phase,
                                        TransitionExecutor::Completion completed) noexcept override
    {
        if (!m_started)
        {
            return E_NOT_VALID_STATE;
        }
        m_harness->xamlCalls.push_back({monitor, effectiveShape, effect, transition.durationMs, phase});
        if (completed)
        {
            m_harness->pendingCompletions.push_back(std::move(completed));
        }
        return S_OK;
    }

    [[nodiscard]] bool IsStarted() const noexcept override
    {
        return m_started;
    }

    [[nodiscard]] HRESULT DegradedReason() const noexcept override
    {
        return m_harness->xamlStartHr == S_FALSE ? m_harness->xamlDegradedHr : S_OK;
    }

  private:
    std::shared_ptr<MockHarness> m_harness;
    uint32_t m_currentTransitionMs = 0U;
    bool m_started = false;
};

class FakeShellLayer final : public IShellLayer
{
  public:
    explicit FakeShellLayer(std::shared_ptr<MockHarness> harness) : m_harness(std::move(harness)) {}

    [[nodiscard]] HRESULT Start(FeatureContext&, Callback callback, shell::ShellState& initialState) noexcept override
    {
        ++m_harness->shellStartCount;
        m_harness->events.push_back("shell.start");
        if (FAILED(m_harness->shellStartHr))
        {
            return m_harness->shellStartHr;
        }
        m_started = true;
        m_harness->shellCallback = std::move(callback);
        initialState = m_harness->initialShellState;
        return m_harness->shellStartHr;
    }

    void Stop() noexcept override
    {
        if (m_started)
        {
            m_started = false;
            m_harness->shellCallback = nullptr;
            m_harness->events.push_back("shell.stop");
        }
    }

    [[nodiscard]] HMONITOR PrimaryMonitor() const noexcept override
    {
        return m_harness->primaryMonitor;
    }

  private:
    std::shared_ptr<MockHarness> m_harness;
    bool m_started = false;
};

std::shared_ptr<MockHarness>* g_activeTestHarness = nullptr;

std::unique_ptr<IFeature> CreateFromActiveHarness()
{
    auto harness = *g_activeTestHarness;
    return CreateTaskbarTransparencyFeatureForTest(std::make_unique<FakeDwmLayer>(harness),
                                                   std::make_unique<FakeXamlLayer>(harness),
                                                   std::make_unique<FakeShellLayer>(harness));
}

TEST(TaskbarTransparencyLifecycleTest, StartFailureRollsBackStartedSubcomponentsInReverseOrderAndMarksFaulted)
{
    ServiceRegistry services;
    ConfigStore store(CreateMemoryBackend());

    // 场景 1：DWM 层启动失败 -> XAML/Shell 不启动，FeatureManager 标记 Faulted。
    {
        auto harness = std::make_shared<MockHarness>();
        harness->dwmStartHr = E_ACCESSDENIED;
        g_activeTestHarness = &harness;

        FeatureManager manager(services, store, MakeWin11OsInfo());
        const std::array regs{FeatureRegistration{"taskbar_transparency", &CreateFromActiveHarness}};
        manager.Register(regs);
        manager.StartAll();

        const auto snap = manager.FindSnapshot("taskbar_transparency");
        ASSERT_TRUE(snap.has_value());
        EXPECT_EQ(snap->status, FeatureStatus::Faulted);
        EXPECT_EQ(snap->lastError, E_ACCESSDENIED);
        EXPECT_EQ(harness->events, (std::vector<std::string>{"dwm.start"}));
        EXPECT_EQ(harness->xamlStartCount, 0);
        EXPECT_EQ(harness->shellStartCount, 0);
    }

    // 场景 2：XAML 层启动失败 -> 已启动的 DWM 层被逆序 Stop，FeatureManager 标记 Faulted。
    {
        auto harness = std::make_shared<MockHarness>();
        harness->xamlStartHr = E_OUTOFMEMORY;
        g_activeTestHarness = &harness;

        FeatureManager manager(services, store, MakeWin11OsInfo());
        const std::array regs{FeatureRegistration{"taskbar_transparency", &CreateFromActiveHarness}};
        manager.Register(regs);
        manager.StartAll();

        const auto snap = manager.FindSnapshot("taskbar_transparency");
        ASSERT_TRUE(snap.has_value());
        EXPECT_EQ(snap->status, FeatureStatus::Faulted);
        EXPECT_EQ(snap->lastError, E_OUTOFMEMORY);
        EXPECT_EQ(harness->events, (std::vector<std::string>{"dwm.start", "xaml.start", "dwm.stop"}));
        EXPECT_EQ(harness->xamlStartsAtProtection, 0);
        EXPECT_EQ(harness->shellStartCount, 0);
    }

    // 场景 3：Shell 层启动失败 -> 先停 XAML 再停 DWM（严格启动逆序），FeatureManager 标记 Faulted。
    {
        auto harness = std::make_shared<MockHarness>();
        harness->shellStartHr = E_UNEXPECTED;
        g_activeTestHarness = &harness;

        FeatureManager manager(services, store, MakeWin11OsInfo());
        const std::array regs{FeatureRegistration{"taskbar_transparency", &CreateFromActiveHarness}};
        manager.Register(regs);
        manager.StartAll();

        const auto snap = manager.FindSnapshot("taskbar_transparency");
        ASSERT_TRUE(snap.has_value());
        EXPECT_EQ(snap->status, FeatureStatus::Faulted);
        EXPECT_EQ(snap->lastError, E_UNEXPECTED);
        EXPECT_EQ(harness->events,
                  (std::vector<std::string>{"dwm.start", "xaml.start", "shell.start", "xaml.stop", "dwm.stop"}));
    }

    g_activeTestHarness = nullptr;
}

TEST(TaskbarTransparencyLifecycleTest, ReportsRunningAndDegradedReasonsInStatusSnapshot)
{
    ServiceRegistry services;
    ConfigStore store(CreateMemoryBackend());
    int monTag = 0;
    const auto mon = reinterpret_cast<HMONITOR>(&monTag);

    // 场景 1：全部子组件健康启动 -> 上报 Running + S_OK。
    {
        auto harness = std::make_shared<MockHarness>();
        harness->initialShellState.monitors.push_back({mon});
        g_activeTestHarness = &harness;

        std::vector<FeatureSnapshot> observed;
        FeatureManager manager(services, store, MakeWin11OsInfo(), [&](std::span<const FeatureSnapshot> snaps) {
            if (!snaps.empty())
            {
                observed.push_back(snaps.front());
            }
        });
        const std::array regs{FeatureRegistration{"taskbar_transparency", &CreateFromActiveHarness}};
        manager.Register(regs);
        manager.StartAll();

        const auto snap = manager.FindSnapshot("taskbar_transparency");
        ASSERT_TRUE(snap.has_value());
        EXPECT_EQ(snap->status, FeatureStatus::Running);
        EXPECT_EQ(snap->lastError, S_OK);
        ASSERT_FALSE(observed.empty());
        EXPECT_EQ(observed.back().status, FeatureStatus::Running);
        EXPECT_EQ(observed.back().lastError, S_OK);
        EXPECT_EQ(harness->xamlStartsAtProtection, 1);
    }

    // 场景 2：XAML 不可用 -> 降级为 Degraded + E_NOINTERFACE，仍只用 DWM 层应用与更新效果。
    {
        auto harness = std::make_shared<MockHarness>();
        harness->xamlStartHr = S_FALSE;
        harness->xamlDegradedHr = E_NOINTERFACE;
        harness->initialShellState.monitors.push_back({mon});
        g_activeTestHarness = &harness;

        FeatureManager manager(services, store, MakeWin11OsInfo());
        const std::array regs{FeatureRegistration{"taskbar_transparency", &CreateFromActiveHarness}};
        manager.Register(regs);
        manager.StartAll();

        const auto snap = manager.FindSnapshot("taskbar_transparency");
        ASSERT_TRUE(snap.has_value());
        EXPECT_EQ(snap->status, FeatureStatus::Degraded);
        EXPECT_EQ(snap->lastError, E_NOINTERFACE);
        EXPECT_EQ(harness->xamlStartsAtProtection, 1);
        EXPECT_FALSE(harness->dwmApplies.empty());
        EXPECT_TRUE(harness->xamlCalls.empty());

        const size_t beforeApplies = harness->dwmApplies.size();
        shell::ShellState maximized;
        maximized.monitors.push_back({mon, true, false, false, false, false});
        shell::ShellStateDiff diff;
        diff.monitors.push_back({mon, false, false});
        harness->shellCallback(maximized, diff);
        EXPECT_GT(harness->dwmApplies.size(), beforeApplies);
        EXPECT_EQ(harness->dwmApplies.back().second.effect.type, TaskbarEffect::SystemDefault);
    }

    // 场景 3：初始启动或随后安装防回滚钩子时降级，仍继续运行 DWM 与 XAML 层。
    for (const auto startHr : {S_FALSE, S_OK})
    {
        auto harness = std::make_shared<MockHarness>();
        harness->dwmStartHr = startHr;
        harness->dwmDegradedHr = HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        harness->initialShellState.monitors.push_back({mon});
        g_activeTestHarness = &harness;

        FeatureManager manager(services, store, MakeWin11OsInfo());
        const std::array regs{FeatureRegistration{"taskbar_transparency", &CreateFromActiveHarness}};
        manager.Register(regs);
        manager.StartAll();

        const auto snap = manager.FindSnapshot("taskbar_transparency");
        ASSERT_TRUE(snap.has_value());
        EXPECT_EQ(snap->status, FeatureStatus::Degraded);
        EXPECT_EQ(snap->lastError, HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
        EXPECT_EQ(harness->xamlStartsAtProtection, 1);
        EXPECT_FALSE(harness->dwmApplies.empty());
        EXPECT_FALSE(harness->xamlCalls.empty());
    }

    g_activeTestHarness = nullptr;
}

TEST(TaskbarTransparencyLifecycleTest, OnSettingsChangedAnimatesAndAppliesTransitionMsImmediately)
{
    ServiceRegistry services;
    ConfigStore store(CreateMemoryBackend());
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kTransitionMs, 167U)));

    int monTag = 0;
    const auto mon = reinterpret_cast<HMONITOR>(&monTag);
    auto harness = std::make_shared<MockHarness>();
    harness->initialShellState.monitors.push_back({mon});
    g_activeTestHarness = &harness;

    FeatureManager manager(services, store, MakeWin11OsInfo());
    const std::array regs{FeatureRegistration{"taskbar_transparency", &CreateFromActiveHarness}};
    manager.Register(regs);
    manager.StartAll();

    // 首帧不带动画直接落位。
    EXPECT_EQ(harness->dwmInitialTransitionMs, 167U);
    EXPECT_EQ(harness->xamlInitialTransitionMs, 167U);
    ASSERT_EQ(harness->xamlCalls.size(), 1U);
    EXPECT_EQ(harness->xamlCalls.back().durationMs, 0U);
    EXPECT_EQ(harness->xamlCalls.back().effect.type, TaskbarEffect::Transparent);

    // 修改 Desktop 效果 -> 状态机产生变化 -> 带当前 TransitionMs（167ms）过渡切换。
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kDesktopEffect, TaskbarEffect::Blur)));
    manager.ApplySettings(store);
    ASSERT_EQ(harness->xamlCalls.size(), 2U);
    EXPECT_EQ(harness->xamlCalls.back().effect.type, TaskbarEffect::Blur);
    EXPECT_EQ(harness->xamlCalls.back().durationMs, 167U);

    // 仅修改 TransitionMs 为 340ms -> 不应触发多余过渡，且新时长立即传入 XAML 层并在下一次切换生效。
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kTransitionMs, 340U)));
    manager.ApplySettings(store);
    EXPECT_EQ(harness->xamlCalls.size(), 2U);
    ASSERT_FALSE(harness->xamlSettingsTransitionMs.empty());
    EXPECT_EQ(harness->xamlSettingsTransitionMs.back(), 340U);

    // 触发最大化状态变化 -> 立即使用新的 340ms 时长。
    shell::ShellState maximized;
    maximized.monitors.push_back({mon, true, false, false, false, false});
    shell::ShellStateDiff diff;
    diff.monitors.push_back({mon, false, false});
    harness->shellCallback(maximized, diff);
    ASSERT_EQ(harness->xamlCalls.size(), 3U);
    EXPECT_EQ(harness->xamlCalls.back().effect.type, TaskbarEffect::SystemDefault);
    EXPECT_EQ(harness->xamlCalls.back().durationMs, 340U);

    // 同时修改 TransitionMs 为 0 与 Maximized 效果为 SolidColor -> 同一批热更新立即按 0ms 生效。
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kTransitionMs, 0U)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kMaximizedEffect, TaskbarEffect::SolidColor)));
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kMaximizedColor, ColorFromArgb(0xEE112233U))));
    manager.ApplySettings(store);
    ASSERT_EQ(harness->xamlCalls.size(), 4U);
    EXPECT_EQ(harness->xamlCalls.back().effect.type, TaskbarEffect::SolidColor);
    EXPECT_EQ(harness->xamlCalls.back().durationMs, 0U);

    ASSERT_EQ(S_OK, store.Set(tb::kTransitionMs, 500U));
    ASSERT_EQ(S_OK, store.Set(tb::kMaximizedEffect, TaskbarEffect::Acrylic));
    manager.ApplySettings(store);
    ASSERT_EQ(harness->xamlCalls.size(), 5U);
    EXPECT_EQ(harness->xamlCalls.back().durationMs, 500U);
    EXPECT_EQ(harness->xamlCalls.back().effect.type, TaskbarEffect::Acrylic);

    // 全屏内的显示重建和分割线变更不能刷新冻结轨道。退出时即使材质未变也需补刷一次。
    maximized.monitors.front().hasFullscreenWindow = true;
    diff.monitors.front().fullscreenChanged = true;
    diff.displayChanged = true;
    harness->shellCallback(maximized, diff);
    ASSERT_EQ(S_OK, store.Set(tb::kHideBorder, false));
    manager.ApplySettings(store);
    EXPECT_EQ(harness->xamlCalls.size(), 5U);
    maximized.monitors.front().hasFullscreenWindow = false;
    diff.displayChanged = false;
    harness->shellCallback(maximized, diff);
    ASSERT_EQ(harness->xamlCalls.size(), 6U);
    EXPECT_EQ(harness->xamlCalls.back().durationMs, 0U);

    manager.StopAll();
    g_activeTestHarness = nullptr;
}

TEST(TaskbarTransparencyLifecycleTest, ToggleEnabledRestoresWithAnimationAndRestartsWithoutExplorerRestart)
{
    ServiceRegistry services;
    ConfigStore store(CreateMemoryBackend());
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kTransitionMs, 220U)));

    int monTag = 0;
    const auto mon = reinterpret_cast<HMONITOR>(&monTag);
    auto harness = std::make_shared<MockHarness>();
    harness->initialShellState.monitors.push_back({mon});
    g_activeTestHarness = &harness;

    FeatureManager manager(services, store, MakeWin11OsInfo());
    const std::array regs{FeatureRegistration{"taskbar_transparency", &CreateFromActiveHarness}};
    manager.Register(regs);
    manager.StartAll();

    ASSERT_EQ(manager.FindSnapshot("taskbar_transparency")->status, FeatureStatus::Running);
    EXPECT_EQ(harness->dwmStartCount, 1);
    EXPECT_EQ(harness->xamlStartCount, 1);
    EXPECT_EQ(harness->shellStartCount, 1);

    // 功能开关置 false -> 按启动逆序 Stop 并带 220ms 动画还原，状态变为 Disabled。
    harness->events.clear();
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kEnabled, false)));
    manager.ApplySettings(store);

    EXPECT_EQ(manager.FindSnapshot("taskbar_transparency")->status, FeatureStatus::Disabled);
    EXPECT_EQ(manager.FindSnapshot("taskbar_transparency")->lastError, S_OK);
    EXPECT_EQ(harness->events, (std::vector<std::string>{"shell.stop", "xaml.stop", "dwm.stop"}));
    ASSERT_EQ(harness->xamlStopTransitionMs.size(), 1U);
    EXPECT_EQ(harness->xamlStopTransitionMs.back(), 220U);

    // 再次启用 -> 同一实例直接 Start，无需重启 explorer。
    harness->events.clear();
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kEnabled, true)));
    manager.ApplySettings(store);

    EXPECT_EQ(manager.FindSnapshot("taskbar_transparency")->status, FeatureStatus::Running);
    EXPECT_EQ(harness->dwmStartCount, 2);
    EXPECT_EQ(harness->xamlStartCount, 2);
    EXPECT_EQ(harness->shellStartCount, 2);
    EXPECT_EQ(harness->events, (std::vector<std::string>{"dwm.start", "xaml.start", "shell.start"}));

    // 全局开关关闭再开启，同样完整停用并免重启恢复。
    ASSERT_TRUE(SUCCEEDED(store.Set(general::kEnabled, false)));
    manager.ApplySettings(store);
    EXPECT_EQ(manager.FindSnapshot("taskbar_transparency")->status, FeatureStatus::Disabled);

    ASSERT_TRUE(SUCCEEDED(store.Set(general::kEnabled, true)));
    manager.ApplySettings(store);
    EXPECT_EQ(manager.FindSnapshot("taskbar_transparency")->status, FeatureStatus::Running);
    EXPECT_EQ(harness->dwmStartCount, 3);

    manager.StopAll();
    g_activeTestHarness = nullptr;
}

TEST(TaskbarTransparencyLifecycleTest, FaultedFeatureCanRecoverAfterDisableAndReenable)
{
    ServiceRegistry services;
    ConfigStore store(CreateMemoryBackend());

    auto harness = std::make_shared<MockHarness>();
    harness->xamlStartHr = E_OUTOFMEMORY;
    g_activeTestHarness = &harness;

    FeatureManager manager(services, store, MakeWin11OsInfo());
    const std::array regs{FeatureRegistration{"taskbar_transparency", &CreateFromActiveHarness}};
    manager.Register(regs);
    manager.StartAll();

    ASSERT_EQ(manager.FindSnapshot("taskbar_transparency")->status, FeatureStatus::Faulted);
    EXPECT_EQ(manager.FindSnapshot("taskbar_transparency")->lastError, E_OUTOFMEMORY);

    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kEnabled, false)));
    manager.ApplySettings(store);
    EXPECT_EQ(manager.FindSnapshot("taskbar_transparency")->status, FeatureStatus::Disabled);

    harness->xamlStartHr = S_OK;
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kEnabled, true)));
    manager.ApplySettings(store);
    EXPECT_EQ(manager.FindSnapshot("taskbar_transparency")->status, FeatureStatus::Running);
    EXPECT_EQ(manager.FindSnapshot("taskbar_transparency")->lastError, S_OK);

    manager.StopAll();
    g_activeTestHarness = nullptr;
}

TEST(TaskbarTransparencyDegradationTest, AccentControllerDegradesWhenHooksUnavailableAndStillAppliesDwm)
{
    // 空 ServiceRegistry（无 HookRegistry）：钩子无法安装，应降级运行但 DWM Apply 与裁剪仍生效。
    ServiceRegistry emptyServices;
    ConfigStore store(CreateMemoryBackend());
    const OsInfo os = MakeWin11OsInfo();

    FeatureStatus reportedStatus = FeatureStatus::Running;
    HRESULT reportedHr = S_OK;
    FeatureContext context("taskbar_transparency", emptyServices, store, os, [&](FeatureStatus st, HRESULT hr) {
        reportedStatus = st;
        reportedHr = hr;
    });

    WNDCLASSW wc{};
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpfnWndProc = ::DefWindowProcW;
    wc.lpszClassName = shell::kPrimaryTaskbarClass.data();
    ASSERT_NE(::RegisterClassW(&wc), 0);
    GP_SCOPE_EXIT
    {
        ::UnregisterClassW(shell::kPrimaryTaskbarClass.data(), ::GetModuleHandleW(nullptr));
    };

    UniqueWindow taskbar(::CreateWindowExW(0, shell::kPrimaryTaskbarClass.data(), L"", WS_POPUP, 100, 200, 600, 80,
                                           nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr));
    ASSERT_TRUE(taskbar);

    AccentController controller;
    EXPECT_EQ(controller.Start(context), S_FALSE);
    EXPECT_TRUE(controller.IsStarted());
    EXPECT_FALSE(controller.HooksInstalled());
    EXPECT_EQ(controller.DegradedReason(), E_NOINTERFACE);
    EXPECT_EQ(reportedStatus, FeatureStatus::Degraded);
    EXPECT_EQ(reportedHr, E_NOINTERFACE);

    // 即使未安装防回滚钩子，直接应用 DWM 特效与胶囊命中裁剪仍正常工作。
    const WindowEffect solid{TaskbarEffect::SolidColor, ColorFromArgb(0xCC203040U)};
    EXPECT_TRUE(SUCCEEDED(controller.Apply(taskbar.get(), TaskbarShape::FullWidth, solid, {})));

    RECT bounds{};
    ASSERT_TRUE(::GetWindowRect(taskbar.get(), &bounds));
    const std::array<RECT, 1> rects{RECT{bounds.left + 80, bounds.top + 8, bounds.left + 320, bounds.top + 72}};
    EXPECT_TRUE(SUCCEEDED(controller.Apply(taskbar.get(), TaskbarShape::CapsuleDock, solid, rects)));
    EXPECT_EQ(controller.UpdateRegion(taskbar.get(), rects, 20), S_OK);

    controller.Stop();
    EXPECT_FALSE(controller.IsStarted());
    EXPECT_EQ(controller.DegradedReason(), S_OK);
}

TEST(TaskbarTransparencyDegradationTest, HookInstallFailureDegradesFeatureWithoutRemovingExistingGroup)
{
    ServiceRegistry services;
    const auto registry = std::make_shared<HookRegistry>();
    services.Register(registry);

    // 预先占用同名钩子组，模拟 DWM 钩子安装失败（ERROR_ALREADY_EXISTS）。
    const std::array preexisting{MakeHook("preexisting", g_preexistingOriginal, PreexistingDetour)};
    ASSERT_EQ(registry->InstallGroup(kDwmHookGroup, preexisting), S_OK);
    GP_SCOPE_EXIT
    {
        (void)registry->UninstallGroup(kDwmHookGroup);
    };

    ConfigStore store(CreateMemoryBackend());
    FeatureManager manager(services, store, MakeWin11OsInfo());
    const std::array regs{FeatureRegistration{"taskbar_transparency", &CreateTaskbarTransparencyFeature}};
    manager.Register(regs);
    manager.StartAll();

    const auto snap = manager.FindSnapshot("taskbar_transparency");
    ASSERT_TRUE(snap.has_value());
    EXPECT_EQ(snap->status, FeatureStatus::Degraded);
    EXPECT_EQ(snap->lastError, HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));

    // 停止本功能不得误卸载他人预占的钩子组。
    manager.StopAll();
    EXPECT_TRUE(registry->IsInstalled(kDwmHookGroup));
}

TEST(TaskbarTransparencyDegradationTest, RealFeatureDegradesWhenXamlHostMissingAndRecoversAcrossRealToggle)
{
    // 场景 1：仅提供 HookRegistry（缺失 XamlHost）-> 降级为 Degraded + E_NOINTERFACE，但 DWM 钩子仍生效。
    {
        ServiceRegistry services;
        const auto registry = std::make_shared<HookRegistry>();
        services.Register(registry);
        ConfigStore store(CreateMemoryBackend());

        FeatureManager manager(services, store, MakeWin11OsInfo());
        const std::array regs{FeatureRegistration{"taskbar_transparency", &CreateTaskbarTransparencyFeature}};
        manager.Register(regs);
        manager.StartAll();

        const auto snap = manager.FindSnapshot("taskbar_transparency");
        ASSERT_TRUE(snap.has_value());
        EXPECT_EQ(snap->status, FeatureStatus::Degraded);
        EXPECT_EQ(snap->lastError, E_NOINTERFACE);
        EXPECT_TRUE(registry->IsInstalled(kDwmHookGroup));

        // 第二个真实实例尝试并发启动触发 AccentController 单实例冲突 -> 返回失败并由 FeatureManager 标记 Faulted。
        FeatureManager secondManager(services, store, MakeWin11OsInfo());
        secondManager.Register(regs);
        secondManager.StartAll();
        const auto secondSnap = secondManager.FindSnapshot("taskbar_transparency");
        ASSERT_TRUE(secondSnap.has_value());
        EXPECT_EQ(secondSnap->status, FeatureStatus::Faulted);
        EXPECT_EQ(secondSnap->lastError, HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));

        manager.StopAll();
        EXPECT_FALSE(registry->IsInstalled(kDwmHookGroup));
    }

    // 场景 2：完整真实服务栈（HookRegistry + XamlHost + RuleEngine + ShellStateSource）下健康启停与免重启重启用。
    {
        EngineThread thread;
        ASSERT_EQ(thread.Start(), S_OK);

        ServiceRegistry services;
        const auto registry = std::make_shared<HookRegistry>();
        const auto shellSource = std::make_shared<shell::ShellStateSource>();
        const auto host = std::make_shared<xaml::XamlHost>(thread);
        const auto ruleEngine = std::make_shared<xaml::RuleEngine>(*host, 26100U);
        services.Register(registry);
        services.Register(shellSource);
        services.Register(host);
        services.Register(ruleEngine);

        ConfigStore store(CreateMemoryBackend());
        FeatureManager manager(services, store, MakeWin11OsInfo());
        const std::array regs{FeatureRegistration{"taskbar_transparency", &CreateTaskbarTransparencyFeature}};
        manager.Register(regs);

        ASSERT_EQ(thread.InvokeSync(
                      [&] {
                          ASSERT_EQ(shellSource->Start(thread), S_OK);
                          ASSERT_EQ(host->AttachExternal(), S_OK);

                          manager.StartAll();
                          const auto runningSnap = manager.FindSnapshot("taskbar_transparency");
                          ASSERT_TRUE(runningSnap.has_value());
                          EXPECT_EQ(runningSnap->status, FeatureStatus::Running);
                          EXPECT_EQ(runningSnap->lastError, S_OK);
                          EXPECT_TRUE(registry->IsInstalled(kDwmHookGroup));
                          EXPECT_EQ(ruleEngine->Stats("taskbar_transparency.xaml").size(), 4U);

                          // 关闭功能开关 -> 停用并撤销钩子与 XAML 规则。
                          ASSERT_TRUE(SUCCEEDED(store.Set(tb::kEnabled, false)));
                          manager.ApplySettings(store);
                          EXPECT_EQ(manager.FindSnapshot("taskbar_transparency")->status, FeatureStatus::Disabled);
                          EXPECT_FALSE(registry->IsInstalled(kDwmHookGroup));
                          EXPECT_TRUE(ruleEngine->Stats("taskbar_transparency.xaml").empty());

                          // 再次开启 -> 免重启重新启动并恢复 Running。
                          ASSERT_TRUE(SUCCEEDED(store.Set(tb::kEnabled, true)));
                          manager.ApplySettings(store);
                          const auto restartedSnap = manager.FindSnapshot("taskbar_transparency");
                          ASSERT_TRUE(restartedSnap.has_value());
                          EXPECT_EQ(restartedSnap->status, FeatureStatus::Running);
                          EXPECT_EQ(restartedSnap->lastError, S_OK);
                          EXPECT_TRUE(registry->IsInstalled(kDwmHookGroup));
                          EXPECT_EQ(ruleEngine->Stats("taskbar_transparency.xaml").size(), 4U);

                          manager.StopAll();
                          host->Detach();
                          shellSource->Stop();
                      },
                      5000),
                  S_OK);
        EXPECT_EQ(thread.Stop(5000), S_OK);
    }
}

} // namespace
