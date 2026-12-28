#include "accent_controller.h"

#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/engine/dwm/dwm_attributes.h>
#include <gp/engine/hook/call_guard.h>
#include <gp/engine/hook/hook_registry.h>
#include <gp/engine/hook/reentrancy.h>
#include <gp/engine/runtime/startup_timing.h>
#include <gp/engine/runtime/unload_scope.h>
#include <gp/engine/shell/taskbar_locator.h>

#include "rules/dwm_rules.h"
#include "transition_coordinator.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <string_view>
#include <utility>

namespace gp::features::taskbar_transparency
{
namespace
{
namespace dwm = engine::dwm;
namespace hook = engine::hook;
using contracts::settings::TaskbarEffect;
using contracts::settings::TaskbarState;
using Composition = dwm::PfnSetWindowCompositionAttribute;
using SetAttribute = decltype(&::DwmSetWindowAttribute);

constexpr char kGroup[] = "taskbar_transparency.dwm";
constexpr size_t kMaxTaskbars = 64;

// ToAccentPolicy 只使用低 8 位标志，整个目标以一次原子写入切换。
struct Target
{
    uint32_t color;
    uint8_t state;
    uint8_t flags;
    uint16_t reserved;

    dwm::AccentPolicy Policy() const noexcept
    {
        return {static_cast<dwm::AccentState>(state), flags, color, 0U};
    }
};

Target MakeTarget(dwm::WindowEffect effect) noexcept
{
    const auto policy = dwm::ToAccentPolicy(effect);
    return {policy.gradientColor, static_cast<uint8_t>(policy.state), static_cast<uint8_t>(policy.flags), 0};
}

static_assert(std::atomic<Target>::is_always_lock_free && std::atomic<HWND>::is_always_lock_free &&
              std::atomic<uint64_t>::is_always_lock_free);

struct Slot
{
    std::atomic<uint64_t> generation{0};
    std::atomic<HWND> hwnd{nullptr};
    std::atomic<Target> target{};

    void Remove() noexcept
    {
        hwnd.store(nullptr);
        generation.fetch_add(1);
    }
};

// 即使卸载排空超时，挂钩也不会访问已经析构的控制器或窗口记录。
std::array<Slot, kMaxTaskbars> g_slots{};
std::atomic_flag g_inUse{};
std::atomic<uint64_t> g_accentCalls{}, g_backdropCalls{}, g_lastAttribute{};
std::atomic<Target> g_lastAccent{};
Composition g_composition = nullptr;
SetAttribute g_setAttribute = &::DwmSetWindowAttribute;
void* g_viewOriginal = nullptr;
void* g_explorerOriginal = nullptr;
thread_local AccentController* g_active = nullptr;

bool Lookup(HWND hwnd, Target& result) noexcept
{
    if (!hwnd)
    {
        return false;
    }
    // 同一窗口的更新只交换 target。跨窗口复用先撤销句柄并递增代次，读方无需等写方。
    for (const auto& slot : g_slots)
    {
        const auto generation = slot.generation.load();
        if (slot.hwnd.load() == hwnd)
        {
            result = slot.target.load();
            return slot.generation.load() == generation;
        }
    }
    return false;
}

template <void** Original> BOOL WINAPI CompositionHook(HWND hwnd, dwm::WINDOWCOMPOSITIONATTRIBDATA* data) noexcept
{
    GP_HOOK_GUARD(kGroup);
    static thread_local size_t depth = 0;
    const hook::ReentrancyGuard guard(depth);
    auto original = std::atomic_ref(g_composition).load(std::memory_order_acquire);
    if constexpr (Original != nullptr)
    {
        if (const auto address = ::InterlockedCompareExchangePointer(Original, nullptr, nullptr))
        {
            original = reinterpret_cast<Composition>(address);
        }
    }
    Target target{};
    if (!guard.IsReentrant() && data && data->Attrib == dwm::kWcaAccentPolicy && Lookup(hwnd, target))
    {
        auto policy = target.Policy();
        dwm::WINDOWCOMPOSITIONATTRIBDATA replacement{dwm::kWcaAccentPolicy, &policy, sizeof(policy)};
        g_lastAccent.store(target, std::memory_order_relaxed);
        g_accentCalls.fetch_add(1, std::memory_order_relaxed);
        return original(hwnd, &replacement);
    }
    return original(hwnd, data);
}

HRESULT WINAPI AttributeHook(HWND hwnd, DWORD attribute, LPCVOID value, DWORD size) noexcept
{
    GP_HOOK_GUARD(kGroup);
    const auto original = std::atomic_ref(g_setAttribute).load(std::memory_order_acquire);
    static thread_local size_t depth = 0;
    const hook::ReentrancyGuard guard(depth);
    Target target{};
    if (!guard.IsReentrant() && (attribute == DWMWA_SYSTEMBACKDROP_TYPE || attribute == DWMWA_USE_HOSTBACKDROPBRUSH) &&
        Lookup(hwnd, target))
    {
        const DWORD replacement = attribute == DWMWA_SYSTEMBACKDROP_TYPE ? static_cast<DWORD>(DWMSBT_NONE) : 0U;
        g_lastAttribute.store((static_cast<uint64_t>(attribute) << 32U) | replacement, std::memory_order_relaxed);
        g_backdropCalls.fetch_add(1, std::memory_order_relaxed);
        return original(hwnd, attribute, &replacement, sizeof(replacement));
    }
    return original(hwnd, attribute, value, size);
}

HRESULT Install(engine::runtime::FeatureContext& context, hook::HookRegistry& registry,
                wil::unique_hmodule& view) noexcept
{
    if (!g_composition)
    {
        g_composition = dwm::GetSetWindowCompositionAttribute();
        if (!g_composition)
        {
            return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        }
    }
    const auto backdrop =
        hook::MakeHook("DwmSetWindowAttribute", g_setAttribute, static_cast<SetAttribute>(&AttributeHook));
    HMODULE module = nullptr;
    const auto explorer = ::GetModuleHandleW(rules::kExplorer);
    if (explorer && ::GetModuleHandleExW(0, rules::kTaskbarView, &module))
    {
        view.reset(module);
        // 两个 IAT 槽原值可能不同，分别保留调用链。缺少任意一项则整组回滚。
        const std::array<hook::HookDefinition, 3> imports{
            hook::IatHookSpec{"Taskbar.View.SWCA", module, rules::kUser32, rules::kCompositionFunction,
                              reinterpret_cast<void*>(&CompositionHook<&g_viewOriginal>), &g_viewOriginal},
            hook::IatHookSpec{"explorer.SWCA", explorer, rules::kUser32, rules::kCompositionFunction,
                              reinterpret_cast<void*>(&CompositionHook<&g_explorerOriginal>), &g_explorerOriginal},
            backdrop};
        const auto hr = registry.InstallGroup(kGroup, imports);
        context.LogInfo("DWM IAT group installation: 0x{:08X}", static_cast<DWORD>(hr));
        if (SUCCEEDED(hr))
        {
            return hr;
        }
        view.reset();
    }
    const std::array hooks{
        hook::MakeHook(rules::kCompositionFunction, g_composition, static_cast<Composition>(&CompositionHook<nullptr>)),
        backdrop};
    const auto hr = registry.InstallGroup(kGroup, hooks);
    context.LogInfo("DWM inline group installation: 0x{:08X}", static_cast<DWORD>(hr));
    return hr;
}

// 只接管当前进程的顶层任务栏，确保离线测试和其他 explorer 实例不会修改桌面 Shell。
bool IsTaskbar(HWND hwnd, bool includeSecondary) noexcept
{
    DWORD pid = 0;
    if (!hwnd || !::GetWindowThreadProcessId(hwnd, &pid) || pid != ::GetCurrentProcessId() ||
        ::GetAncestor(hwnd, GA_ROOT) != hwnd)
    {
        return false;
    }
    wchar_t name[64]{};
    if (!::GetClassNameW(hwnd, name, static_cast<int>(std::size(name))))
    {
        return false;
    }
    return engine::shell::kPrimaryTaskbarClass == name ||
           (includeSecondary && engine::shell::kSecondaryTaskbarClass == name);
}

HRESULT SetHostBackdrop(HWND hwnd, BOOL enabled) noexcept
{
    return ::DwmSetWindowAttribute(hwnd, DWMWA_USE_HOSTBACKDROPBRUSH, &enabled, sizeof(enabled));
}

// 仅引擎线程使用，按槽位保存接管前的属性。
struct Window
{
    DWM_SYSTEMBACKDROP_TYPE backdrop = DWMSBT_AUTO;
    BOOL host = FALSE;
};

std::array<Window, kMaxTaskbars> g_windows{};

size_t Find(HWND hwnd) noexcept
{
    for (size_t i = 0; i < g_slots.size(); ++i)
    {
        if (g_slots[i].hwnd.load() == hwnd)
        {
            return i;
        }
    }
    return g_slots.size();
}

void Restore(size_t index, const engine::runtime::FeatureContext& context) noexcept
{
    auto& slot = g_slots[index];
    const HWND hwnd = slot.hwnd.load();
    slot.Remove();
    if (!IsTaskbar(hwnd, true))
    {
        return;
    }
    const auto& saved = g_windows[index];
    const auto accent = dwm::SetAccentPolicy(hwnd, {});
    const auto host = SetHostBackdrop(hwnd, saved.host);
    const auto backdrop = dwm::SetSystemBackdrop(hwnd, saved.backdrop);
    const auto refresh = ::PostMessageW(hwnd, WM_DWMCOMPOSITIONCHANGED, 0, 0);
    if (FAILED(accent) || FAILED(host) || FAILED(backdrop) || !refresh)
    {
        engine::runtime::UnloadScope::Fail(E_FAIL);
        context.LogWarn("taskbar restore incomplete: hwnd={} accent={} host={} backdrop={} refresh={}",
                        static_cast<void*>(hwnd), accent, host, backdrop, refresh);
    }
}
} // namespace

AccentController::~AccentController() noexcept
{
    Stop();
}

AccentHookStats AccentController::Stats() noexcept
{
    const auto last = g_lastAttribute.load();
    return {g_accentCalls.load(), g_lastAccent.load().Policy(), g_backdropCalls.load(), static_cast<DWORD>(last >> 32U),
            static_cast<DWORD>(last)};
}

HRESULT AccentController::Start(engine::runtime::FeatureContext& context) noexcept
{
    const auto hr = StartEffects(context, LoadSettings(context.Config()));
    return FAILED(hr) ? hr : EnableProtection();
}

HRESULT AccentController::StartEffects(engine::runtime::FeatureContext& context,
                                       const TransparencySettings& settings) noexcept
{
    if (IsStarted())
    {
        return S_OK;
    }
    if (g_inUse.test_and_set())
    {
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }

    m_hooksInstalled = false;
    m_degradedHr = S_OK;

    m_context = &context;
    g_active = this;
    // 先监听再枚举，覆盖启动间隙新建及同一显示器上单独销毁、重建的任务栏。
    m_events = ::SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_SHOW, nullptr, OnWindowEvent,
                                 ::GetCurrentProcessId(), 0, WINEVENT_OUTOFCONTEXT);
    if (!m_events)
    {
        const auto error = base::core::HResultFromLastError();
        Stop();
        return error;
    }
    OnSettingsChanged(settings);
    return S_OK;
}

HRESULT AccentController::EnableProtection() noexcept
{
    if (!m_context)
    {
        return E_NOT_VALID_STATE;
    }
    if (m_hooksInstalled || FAILED(m_degradedHr))
    {
        return m_hooksInstalled ? S_OK : S_FALSE;
    }
    auto& context = *m_context;
    if (auto* registry = context.Services().Get<hook::HookRegistry>(); registry != nullptr)
    {
        engine::runtime::MarkStartup(engine::runtime::StartupEvent::DwmInstallBegin);
        const HRESULT installHr = Install(context, *registry, m_view);
        engine::runtime::MarkStartup(engine::runtime::StartupEvent::DwmInstallEnd);
        if (SUCCEEDED(installHr))
        {
            m_hooksInstalled = true;
        }
        else
        {
            // 钩子安装失败时降级运行：仍直接应用 DWM 效果（可能被 explorer 重置），并记录降级原因。
            m_degradedHr = installHr;
            context.LogWarn("DWM hook installation failed (hr=0x{:08X}); continuing in degraded mode without "
                            "anti-rollback hooks",
                            static_cast<DWORD>(installHr));
        }
    }
    else
    {
        m_degradedHr = E_NOINTERFACE;
        context.LogWarn("HookRegistry unavailable (hr=0x{:08X}); continuing in degraded mode without anti-rollback "
                        "hooks",
                        static_cast<DWORD>(m_degradedHr));
    }

    if (!m_hooksInstalled)
    {
        context.ReportStatus(engine::runtime::FeatureStatus::Degraded, m_degradedHr);
        return S_FALSE;
    }
    return S_OK;
}

void AccentController::Stop() noexcept
{
    if (!m_context)
    {
        return;
    }
    g_active = nullptr;
    if (m_events && !::UnhookWinEvent(m_events))
    {
        m_context->LogWarn("taskbar event removal failed: {}", ::GetLastError());
    }
    m_events = nullptr;
    if (m_hooksInstalled)
    {
        auto* registry = m_context->Services().Get<hook::HookRegistry>();
        const auto hr = registry ? registry->UninstallGroup(kGroup) : E_NOINTERFACE;
        if (FAILED(hr))
        {
            engine::runtime::UnloadScope::Fail(hr);
            m_context->LogWarn("DWM hook removal failed: 0x{:08X}", static_cast<DWORD>(hr));
            // 拆卸失败时 IAT 仍可能指向本模块，保留其宿主引用，撤掉全部策略后只透传。
            (void)m_view.release();
        }
        m_hooksInstalled = false;
    }
    m_view.reset();
    for (size_t i = 0; i < g_slots.size(); ++i)
    {
        if (g_slots[i].hwnd.load())
        {
            Restore(i, *m_context);
        }
    }
    m_degradedHr = S_OK;
    m_context = nullptr;
    g_inUse.clear();
}

void AccentController::Discover(HWND hwnd) noexcept
{
    if (IsTaskbar(hwnd, m_settings.applyToSecondary) && Find(hwnd) == g_slots.size())
    {
        auto target = m_settings.EffectFor(TaskbarState::Desktop);
        if (m_transitions)
        {
            target = m_transitions->Target(::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), target);
        }
        (void)Apply(hwnd, target);
    }
}

void CALLBACK AccentController::OnWindowEvent(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child,
                                              DWORD, DWORD) noexcept
{
    // OUTOFCONTEXT 始终回到注册 STA，迟到的旧事件不得交给下一次启动的控制器。
    if (!g_active || g_active->m_events != hook || !hwnd || object != OBJID_WINDOW || child != CHILDID_SELF)
    {
        return;
    }
    if (event == EVENT_OBJECT_DESTROY)
    {
        if (const auto index = Find(hwnd); index != g_slots.size())
        {
            g_slots[index].Remove();
        }
        return;
    }
    g_active->Discover(hwnd);
}

void AccentController::OnSettingsChanged(const TransparencySettings& settings) noexcept
{
    if (!m_context)
    {
        return;
    }
    m_settings = settings;
    for (size_t i = 0; i < g_slots.size(); ++i)
    {
        const HWND hwnd = g_slots[i].hwnd.load();
        if (!hwnd)
        {
            continue;
        }
        if (!IsTaskbar(hwnd, settings.applyToSecondary))
        {
            Restore(i, *m_context);
            continue;
        }
        // 已接管窗口的材质由协调器按各屏状态切换，避免先重置到 Desktop。
        if (!m_transitions)
        {
            (void)Apply(hwnd, settings.EffectFor(TaskbarState::Desktop));
        }
    }
    engine::runtime::MarkStartup(engine::runtime::StartupEvent::WindowScanBegin);
    ::EnumWindows(
        [](HWND hwnd, LPARAM param) noexcept -> BOOL {
            reinterpret_cast<AccentController*>(param)->Discover(hwnd);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(this));
    engine::runtime::MarkStartup(engine::runtime::StartupEvent::WindowScanEnd);
}

HRESULT AccentController::Apply(HWND hwnd, dwm::WindowEffect effect) noexcept
{
    if (!m_context)
    {
        return E_NOT_VALID_STATE;
    }
    if (!hwnd || !contracts::settings::IsValidTaskbarEffect(effect.type))
    {
        return E_INVALIDARG;
    }
    if (!IsTaskbar(hwnd, m_settings.applyToSecondary))
    {
        return S_FALSE;
    }
    auto index = Find(hwnd);
    const bool first = index == g_slots.size();
    if (effect.type == TaskbarEffect::SystemDefault)
    {
        if (!first)
        {
            Restore(index, *m_context);
        }
        return S_OK;
    }
    if (first)
    {
        index = Find(nullptr);
        if (index == g_slots.size())
        {
            return HRESULT_FROM_WIN32(ERROR_TOO_MANY_OPEN_FILES);
        }
        auto& saved = g_windows[index];
        saved = {};
        // 部分版本只支持写入，读不到时恢复系统默认值并通知 Shell 重绘。
        (void)::DwmGetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &saved.backdrop, sizeof(saved.backdrop));
        (void)::DwmGetWindowAttribute(hwnd, DWMWA_USE_HOSTBACKDROPBRUSH, &saved.host, sizeof(saved.host));
    }
    const auto target = MakeTarget(effect);

    g_slots[index].target.store(target);
    g_slots[index].hwnd.store(hwnd);
    const auto backdrop = dwm::SetSystemBackdrop(hwnd, DWMSBT_NONE);
    const auto host = SetHostBackdrop(hwnd, FALSE);
    const auto accent = dwm::SetAccentPolicy(hwnd, target.Policy());
    if (first)
    {
        m_context->LogInfo("first DWM apply: hwnd={} accent={} host={} backdrop={}", static_cast<void*>(hwnd), accent,
                           host, backdrop);
    }
    if (FAILED(accent))
    {
        Restore(index, *m_context);
        return accent;
    }
    return FAILED(host) || FAILED(backdrop) ? S_FALSE : S_OK;
}

} // namespace gp::features::taskbar_transparency
