#include "xaml_background.h"

#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/runtime/startup_timing.h>
#include <gp/engine/runtime/unload_scope.h>
#include <gp/engine/shell/taskbar_locator.h>
#include <gp/engine/xaml/xaml_host.h>

#include "accent_controller.h"
#include "rules/taskbar_rules.h"

#include <wil/result.h>

#include <algorithm>
#include <array>
#include <map>
#include <mutex>
#include <utility>

namespace gp::features::taskbar_transparency
{
namespace xaml = engine::xaml;
using contracts::settings::TaskbarEffect;
using detail::Appearance;
using detail::Host;
using detail::Part;
using engine::runtime::EngineThread;
using engine::runtime::FeatureStatus;
using xaml::ElementHandle;
using xaml::PropertyId;
using xaml::TransitionSpec;

namespace detail
{
const Host* ResolveHost(const xaml::ElementMirror& mirror, ElementHandle element, std::span<const Host> hosts)
{
    const auto leaf = mirror.Find(element);
    if (!leaf)
    {
        return nullptr;
    }
    HWND window = leaf->hostWindow;
    if (!window)
    {
        for (const auto parent : mirror.Ancestors(element))
        {
            if (const auto node = mirror.Find(parent); node && node->hostWindow)
            {
                window = node->hostWindow;
                break;
            }
        }
    }
    const Host* result = nullptr;
    for (const auto& host : hosts)
    {
        if (window)
        {
            if (window == host.island || window == host.window)
            {
                return &host;
            }
        }
        else if (leaf->threadId && host.threadId == leaf->threadId)
        {
            if (result)
            {
                return nullptr;
            }
            result = &host;
        }
    }
    return result;
}

Actions ElementActions(Part part, const Appearance& appearance)
{
    if ((appearance.phase == Phase::Restore || appearance.phase == Phase::Cover) && part == Part::Fill)
    {
        // 保持原绑定直到真正交接，反向淡出才能从当前帧继续。
        return {{PropertyId::Opacity, 1.0}};
    }
    if (appearance.effect.type == TaskbarEffect::SystemDefault)
    {
        return {};
    }
    if (part == Part::Fill || appearance.hideBorder)
    {
        // 纯色全宽同样由 DWM Gradient 完成。
        return {{PropertyId::Opacity, 0.0}};
    }
    return {};
}

} // namespace detail

namespace
{
constexpr std::string_view kOwner = "taskbar_transparency.xaml";
constexpr std::string_view kFallback = "taskbar_transparency.xaml.fallback";
constexpr DWORD kCheckDelayMs = 5000;

bool PreHide(std::wstring_view id, const TransparencySettings& settings) noexcept
{
    if (!settings.applyToSecondary)
    {
        return false;
    }
    const auto desktop = settings.EffectFor(contracts::settings::TaskbarState::Desktop);
    return (id == rules::kRuleIdBackgroundFill && desktop.type != TaskbarEffect::SystemDefault) ||
           ((id == rules::kRuleIdBackgroundStroke || id == rules::kRuleIdScreenEdgeStroke) && settings.hideBorder);
}

Part Identify(std::wstring_view id) noexcept
{
    return id == rules::kRuleIdBackgroundFill ? Part::Fill : Part::Stroke;
}

std::vector<Host> EnumerateHosts()
{
    std::vector<Host> hosts;
    for (const auto& bar : engine::shell::EnumerateTaskbars())
    {
        DWORD pid = 0;
        if (!::GetWindowThreadProcessId(bar.hwnd, &pid) || pid != ::GetCurrentProcessId())
        {
            continue;
        }
        auto island = engine::shell::FindXamlHostChild(bar.hwnd);
        if (!island)
        {
            island = bar.hwnd;
        }
        hosts.push_back({bar.hwnd, island, bar.monitor, ::GetWindowThreadProcessId(island, nullptr), bar.primary});
    }
    return hosts;
}

struct AnimationGroup
{
    TransitionExecutor::Completion onRelease;

    ~AnimationGroup() noexcept
    {
        try
        {
            onRelease();
        }
        catch (...)
        {
            // UI 线程释放最后一项时不得让投递异常逸出。
        }
    }
};

struct Entry
{
    std::string_view owner;
    std::wstring id;
    Part part;
    Host host;
    bool removed = false;
    bool ready = false;
};
} // namespace

struct XamlBackground::State : std::enable_shared_from_this<State>
{
    engine::runtime::FeatureContext& context;
    AccentController& accent;
    xaml::XamlHost& host;
    xaml::RuleEngine& engine;
    EngineThread& thread;
    HostEnumerator enumerateHosts;
    TransparencySettings settings;
    xaml::XamlHost::Subscription subscription;
    EngineThread::TimerId check = 0;
    std::map<ElementHandle, Entry> entries;
    std::map<HMONITOR, Appearance> overrides;
    std::mutex dispatch;
    bool stopped = false;
    bool queued = false;
    bool waitingForRules = false;
    bool otherFailure = false;

    State(engine::runtime::FeatureContext& ctx, AccentController& controller, xaml::XamlHost& source,
          xaml::RuleEngine& rulesEngine, HostEnumerator enumerate, const TransparencySettings& initialSettings)
        : context(ctx), accent(controller), host(source), engine(rulesEngine), thread(source.Engine()),
          enumerateHosts(enumerate ? enumerate : EnumerateHosts), settings(initialSettings)
    {
    }

    Appearance Current(HMONITOR monitor) const
    {
        if (const auto it = overrides.find(monitor); it != overrides.end())
        {
            return it->second;
        }
        return {settings.EffectFor(contracts::settings::TaskbarState::Desktop), settings.hideBorder};
    }

    // UI 端只投递值，Stop 与投递串行，队列中迟到的工作不再借用引擎服务。
    template <class F> void Post(F task)
    {
        const std::lock_guard lock(dispatch);
        if (!stopped)
        {
            (void)thread.Post([weak = weak_from_this(), task] {
                if (auto state = weak.lock(); state && !state->stopped)
                {
                    task(*state);
                }
            });
        }
    }

    void ReportFailure(HRESULT hr) noexcept
    {
        otherFailure = true;
        waitingForRules = false;
        context.ReportStatus(FeatureStatus::Degraded, hr);
    }

    void RecoverIfReady()
    {
        if (!waitingForRules || FAILED(accent.DegradedReason()))
        {
            return;
        }
        // 只在所有必需规则都已定位并成功应用时解除降级。
        for (const auto& rule : rules::GetTaskbarRulesForBuild(context.Os().build))
        {
            if (std::ranges::none_of(entries, [&](const auto& item) {
                    const auto& entry = item.second;
                    return entry.id == rule.id && !entry.removed && entry.ready;
                }))
            {
                return;
            }
        }
        waitingForRules = false;
        context.LogInfo("All required taskbar rules matched after startup");
        context.ReportStatus(FeatureStatus::Running, S_OK);
    }

    void Unavailable(ElementHandle handle, HRESULT hr)
    {
        auto& entry = entries.at(handle);
        entry.ready = false;
        (void)engine.SetElementValues(entry.owner, entry.id, handle, {});
        context.LogWarn("XAML element {} unavailable: 0x{:08X}", handle, static_cast<DWORD>(hr));
        ReportFailure(hr);
    }

    HRESULT Render(ElementHandle handle, Entry& entry, TransitionSpec transition)
    {
        const auto actions = detail::ElementActions(entry.part, Current(entry.host.monitor));
        RETURN_IF_FAILED(engine.SetElementValues(entry.owner, entry.id, handle, actions, transition));
        entry.ready = true;
        return S_OK;
    }

    void Refresh(bool force, HMONITOR only = nullptr, TransitionSpec transition = {}, bool settingsChanged = false)
    {
        const auto hosts = enumerateHosts();
        std::map<ElementHandle, Entry> matches;
        // 先按窗口选主规则，另一屏仍可使用备选。副屏关闭时也参与消歧。
        for (const auto owner : {kOwner, kFallback})
        {
            for (const auto& stat : engine.Stats(owner))
            {
                const auto part = Identify(stat.id);
                // 没有窗口归属时仅保留桌面仍需的预写。全宽系统默认外观连分割线也要还原。
                const bool keepUnresolved =
                    PreHide(rules::kRuleIdBackgroundFill, settings) && PreHide(stat.id, settings);
                for (const auto handle : stat.elements)
                {
                    const auto target = detail::ResolveHost(host.Mirror(), handle, hosts);
                    if (!target || (!target->primary && !settings.applyToSecondary) ||
                        std::ranges::any_of(matches, [&](const auto& item) {
                            return item.second.host.window == target->window && item.second.id == stat.id;
                        }))
                    {
                        // 早期 Add 可先于窗口枚举。未进入 entries 的预写也必须在失去接管资格时撤销。
                        if (owner == kOwner && !entries.contains(handle) && (target || !keepUnresolved))
                        {
                            (void)engine.SetElementValues(owner, stat.id, handle, {});
                        }
                        continue;
                    }
                    auto& match = matches[handle];
                    match.host = *target;
                    match.owner = owner;
                    match.id = stat.id;
                    match.part = part;
                }
            }
        }

        for (auto current = entries.begin(); current != entries.end();)
        {
            auto& [handle, entry] = *current;
            const auto match = matches.find(handle);
            if (!entry.removed && match != matches.end() && match->second.owner == entry.owner &&
                match->second.id == entry.id && match->second.host.window == entry.host.window &&
                match->second.host.island == entry.host.island && match->second.host.monitor == entry.host.monitor)
            {
                ++current;
                continue;
            }
            // Remove 已由 RuleStore 撤销。旧元素的迟到清理不能改写复用该句柄的新元素。
            if (!entry.removed)
            {
                (void)engine.SetElementValues(entry.owner, entry.id, handle, {}, {settings.transitionMs});
            }
            current = entries.erase(current);
        }

        for (auto& [handle, match] : matches)
        {
            auto [it, added] = entries.try_emplace(handle, std::move(match));
            auto& entry = it->second;
            // 已有显示器的材质由过渡编排交接，尚无覆盖的元素直接跟随桌面设置。
            if (added || (force && (!only || only == entry.host.monitor)) ||
                (settingsChanged &&
                 (entry.part == Part::Stroke || (entry.part == Part::Fill && !overrides.contains(entry.host.monitor)))))
            {
                const auto hr = Render(handle, entry, added ? TransitionSpec{} : transition);
                if (FAILED(hr))
                {
                    Unavailable(handle, hr);
                }
            }
        }
        RecoverIfReady();
    }

    void QueueRefresh(const xaml::TreeChange& change)
    {
        if (change.kind == xaml::TreeChange::Kind::Remove)
        {
            const auto it = entries.find(change.handle);
            if (it == entries.end())
            {
                return;
            }
            it->second.removed = true;
        }
        if (!queued)
        {
            queued = SUCCEEDED(thread.Post([weak = weak_from_this()] {
                if (auto state = weak.lock(); state && !state->stopped)
                {
                    state->queued = false;
                    state->Refresh(false);
                }
            }));
        }
    }

    void Check()
    {
        check = 0;
        const auto primary = engine.Stats(kOwner);
        const auto fallback = engine.Stats(kFallback);
        bool degraded = false;
        for (const auto& rule : primary)
        {
            const auto it = std::ranges::find(fallback, rule.id, &xaml::RuleStats::id);
            if (!rule.hits && (it == fallback.end() || !it->hits))
            {
                context.LogWarn("rule {} matched 0 elements on build {}", base::core::WideToUtf8(rule.id),
                                context.Os().build);
                degraded = true;
            }
        }
        if (degraded && !otherFailure && SUCCEEDED(accent.DegradedReason()))
        {
            waitingForRules = true;
            context.ReportStatus(FeatureStatus::Degraded, HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
        }
    }

    HRESULT Start()
    {
        const auto build = context.Os().build;
        const auto definitions = rules::GetTaskbarRulesForBuild(build);
        RETURN_HR_IF(E_NOTIMPL, definitions.empty());
        // 加载器可能已等待早期挂入。复用现有连接，预先注册规则即可接住异步首批 Add。
        const auto attach = host.AttachWhenReady({});
        if (FAILED(attach) && attach != E_NOT_VALID_STATE)
        {
            return attach;
        }
        subscription = host.Subscribe([weak = weak_from_this()](const xaml::TreeChange& change) {
            if (auto state = weak.lock(); state && !state->stopped)
            {
                state->QueueRefresh(change);
            }
        });
        RETURN_HR_IF(E_FAIL, !subscription);
        const auto& fallback = rules::GetFallbackSelectorsForBuild(build);
        const std::array selectors{fallback.backgroundFill, fallback.backgroundStroke, fallback.screenEdgeStroke};
        std::vector<xaml::ElementRule> group(definitions.begin(), definitions.end());
        for (auto& rule : group)
        {
            if (rule.id == rules::kRuleIdBackgroundFill)
            {
                rule.onMatched = []() noexcept {
                    engine::runtime::MarkStartup(engine::runtime::StartupEvent::BackgroundMatch);
                };
                rule.onWritten = [](PropertyId property, const xaml::PropertyValue& value) noexcept {
                    const auto opacity = std::get_if<double>(&value);
                    if (property == PropertyId::Opacity && opacity && *opacity == 0.0)
                    {
                        engine::runtime::MarkStartup(engine::runtime::StartupEvent::BackgroundWrite);
                    }
                };
            }
            if (!PreHide(rule.id, settings))
            {
                rule.actions = {};
            }
        }
        for (const auto owner : {kOwner, kFallback})
        {
            if (owner == kFallback)
            {
                std::vector<xaml::ElementRule> alternatives;
                for (size_t i = 0; i < group.size(); ++i)
                {
                    if (group[i].selector == selectors.at(i))
                    {
                        continue;
                    }
                    auto& rule = alternatives.emplace_back(group[i]);
                    rule.selector = selectors.at(i);
                    rule.onMatched = nullptr;
                    // 宽泛选择器只能收集命中。与主规则同时命中时不能再压入一层隐藏动作。
                    rule.actions = {};
                }
                group = std::move(alternatives);
                if (group.empty())
                {
                    continue;
                }
            }
            RETURN_IF_FAILED(engine.ApplyRuleSet(owner, group));
            if (owner == kOwner)
            {
                engine::runtime::MarkStartup(engine::runtime::StartupEvent::BackgroundRules);
            }
        }
        check = thread.PostDelayed(
            [weak = weak_from_this()] {
                if (auto state = weak.lock(); state && !state->stopped)
                {
                    state->Check();
                }
            },
            kCheckDelayMs);
        RETURN_HR_IF(E_FAIL, !check);
        Refresh(true);
        return S_OK;
    }

    void Stop() noexcept
    {
        {
            const std::lock_guard lock(dispatch);
            stopped = true;
        }
        subscription.reset();
        if (check)
        {
            (void)thread.Cancel(check);
        }
        // 卸载回执必须对应最终原值，不能在队列内再启动一段异步动画。
        const TransitionSpec transition{engine::runtime::UnloadScope::Active() ? 0U : settings.transitionMs};
        (void)engine.RemoveRuleSet(kFallback, transition);
        (void)engine.RemoveRuleSet(kOwner, transition);
    }
};

XamlBackground::~XamlBackground() noexcept
{
    Stop();
}

HRESULT XamlBackground::Start(engine::runtime::FeatureContext& context, const TransparencySettings& settings) noexcept
try
{
    if (m_state)
    {
        return S_OK;
    }
    m_degradedHr = S_OK;
    auto host = context.Services().Get<xaml::XamlHost>();
    auto engine = context.Services().Get<xaml::RuleEngine>();
    if (!host || !engine)
    {
        m_degradedHr = E_NOINTERFACE;
        context.LogWarn("XAML host or rule engine unavailable (hr=0x{:08X}); continuing in DWM-only degraded mode",
                        static_cast<DWORD>(m_degradedHr));
        context.ReportStatus(FeatureStatus::Degraded, m_degradedHr);
        return S_FALSE;
    }
    auto state = std::make_shared<State>(context, m_accent, *host, *engine, m_enumerate, settings);
    auto rollback = base::core::MakeScopeExit([&]() noexcept { state->Stop(); });
    const auto hr = state->Start();
    if (FAILED(hr))
    {
        m_degradedHr = hr;
        context.LogWarn("XAML background unavailable (hr=0x{:08X}); continuing in DWM-only degraded mode",
                        static_cast<DWORD>(hr));
        context.ReportStatus(FeatureStatus::Degraded, hr);
        return S_FALSE;
    }
    rollback.Dismiss();
    m_state = std::move(state);
    return S_OK;
}
CATCH_RETURN()

void XamlBackground::Stop() noexcept
{
    m_degradedHr = S_OK;
    if (auto state = std::exchange(m_state, {}))
    {
        state->Stop();
    }
}

void XamlBackground::OnSettingsChanged(const TransparencySettings& settings) noexcept
try
{
    if (m_state)
    {
        // 不重新注册规则，保留已接管元素的原始本地值和当前动画。
        for (const auto& rule : rules::GetTaskbarRulesForBuild(m_state->context.Os().build))
        {
            const auto actions = PreHide(rule.id, settings) ? rule.actions : std::span<const xaml::PropertyAction>{};
            THROW_IF_FAILED(m_state->engine.SetDefaultActions(kOwner, rule.id, actions));
        }
        m_state->settings = settings;
        for (auto& [monitor, appearance] : m_state->overrides)
        {
            appearance.hideBorder = settings.hideBorder;
        }
        m_state->Refresh(false, nullptr, {settings.transitionMs}, true);
    }
}
catch (...)
{
    m_state->ReportFailure(wil::ResultFromCaughtException());
}

void XamlBackground::Forget(HMONITOR monitor) noexcept
{
    if (m_state)
    {
        m_state->overrides.erase(monitor);
    }
}

HRESULT XamlBackground::SetAppearance(HMONITOR monitor, engine::dwm::WindowEffect effect, TransitionSpec transition,
                                      Phase phase, TransitionExecutor::Completion completed) noexcept
try
{
    RETURN_HR_IF(E_NOT_VALID_STATE, !m_state);
    RETURN_HR_IF(E_INVALIDARG, !monitor || !contracts::settings::IsValidTaskbarEffect(effect.type));
    // 没有交接回调时不会再收到 Normal，直接还原本地值，避免停在过渡用的 Opacity = 1。
    if (phase == Phase::Restore && !completed)
    {
        phase = Phase::Normal;
    }
    m_state->overrides[monitor] = {effect, m_state->settings.hideBorder, phase};
    if (completed)
    {
        auto group = std::make_shared<AnimationGroup>();
        group->onRelease = [weak = std::weak_ptr<State>(m_state), done = std::move(completed)] {
            if (const auto state = weak.lock())
            {
                state->Post([done](State&) { done(); });
            }
        };
        transition.group = std::move(group);
    }
    m_state->Refresh(true, monitor, transition);
    return S_OK;
}
CATCH_RETURN()

} // namespace gp::features::taskbar_transparency
