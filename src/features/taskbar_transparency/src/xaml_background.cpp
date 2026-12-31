#include "xaml_background.h"

#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/runtime/startup_timing.h>
#include <gp/engine/runtime/unload_scope.h>
#include <gp/engine/shell/taskbar_locator.h>
#include <gp/engine/xaml/element_backdrop.h>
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
using contracts::settings::TaskbarShape;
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

Actions ElementActions(Part part, const Appearance& appearance, bool hovered, bool embedded)
{
    const bool capsule = appearance.shape != TaskbarShape::FullWidth;
    if ((appearance.phase == Phase::Restore || appearance.phase == Phase::Cover ||
         (appearance.phase == Phase::Expand && appearance.effect.type == TaskbarEffect::SystemDefault)) &&
        part == Part::Fill)
    {
        // 保持原绑定直到真正交接，反向淡出才能从当前帧继续。
        return {{PropertyId::Opacity, 1.0}};
    }
    if (appearance.phase == Phase::Expand)
    {
        if (part == Part::Icons)
        {
            return {{PropertyId::Margin, xaml::Thickness{}}};
        }
        if (part == Part::Tray)
        {
            if (embedded)
            {
                return {{PropertyId::Opacity, 1.0}};
            }
            return {{PropertyId::Margin, xaml::Thickness{}}, {PropertyId::Opacity, 1.0}};
        }
    }
    if (!capsule && appearance.effect.type == TaskbarEffect::SystemDefault)
    {
        return {};
    }
    if (part == Part::Fill || (part == Part::Stroke && (capsule || appearance.hideBorder)))
    {
        // 纯色全宽同样由 DWM Gradient 完成。
        return {{PropertyId::Opacity, 0.0}};
    }
    if (!capsule || part == Part::Stroke)
    {
        return {};
    }
    const double gap = appearance.metrics.floatMargin;
    Actions actions;
    // 内嵌托盘随图标容器一起上移，重复写入 Margin 会产生两倍悬浮间距。
    if (!embedded)
    {
        actions.push_back({PropertyId::Margin, xaml::Thickness{0, 0, 0, gap}});
    }
    if (part == Part::Tray)
    {
        const bool visible = appearance.shape == TaskbarShape::SegmentedCapsule || hovered;
        actions.push_back({PropertyId::Opacity, visible ? 1.0 : 0.0});
    }
    return actions;
}

Actions BackdropActions(RECT content, const Appearance& appearance, bool visible, UINT dpi)
{
    if (appearance.shape == TaskbarShape::FullWidth || ::IsRectEmpty(&content))
    {
        return {};
    }
    const auto& metrics = appearance.metrics;
    const auto& effect = appearance.effect;
    const double pad = metrics.horizontalPadding;
    const double width = content.right - content.left + 2 * pad;
    const double height = content.bottom - content.top;
    const double radius = std::min<double>(metrics.cornerRadius, std::min(width, height) / 2);
    const double line = 96.0 / (dpi ? dpi : 96U);
    xaml::PropertyValue brush = base::config::Color{};
    if (effect.type == TaskbarEffect::SolidColor)
    {
        brush = effect.color;
    }
    else if (effect.type == TaskbarEffect::Acrylic || effect.type == TaskbarEffect::Blur)
    {
        auto tint = effect.color;
        const double opacity = tint.a / 255.0;
        tint.a = 255;
        brush = xaml::HostBackdropAcrylicSpec{tint, opacity, effect.type == TaskbarEffect::Blur ? 0.0 : 0.5};
    }
    return {{PropertyId::Width, width},
            {PropertyId::Height, height},
            {PropertyId::Margin, xaml::Thickness{content.left - pad, static_cast<double>(content.top), 0, 0}},
            {PropertyId::CornerRadius, xaml::CornerRadius{radius, radius, radius, radius}},
            {PropertyId::Background, brush},
            {PropertyId::BorderBrush, metrics.borderColor},
            {PropertyId::BorderThickness, xaml::Thickness{line, line, line, line}},
            {PropertyId::Opacity, visible ? 1.0 : 0.0}};
}

Actions FullWidthBackdrop(RECT bounds, Appearance appearance, UINT dpi)
{
    appearance.shape = TaskbarShape::CapsuleDock;
    appearance.metrics = {0, 0, 0, {}};
    return BackdropActions(bounds, appearance, true, dpi);
}

RECT PhysicalBounds(RECT bounds, POINT origin, UINT dpi) noexcept
{
    const auto scale = [dpi](LONG value) { return ::MulDiv(value, static_cast<int>(dpi ? dpi : 96U), 96); };
    return {origin.x + scale(bounds.left), origin.y + scale(bounds.top), origin.x + scale(bounds.right),
            origin.y + scale(bounds.bottom)};
}
} // namespace detail

namespace
{
constexpr std::string_view kOwner = "taskbar_transparency.xaml";
constexpr std::string_view kFallback = "taskbar_transparency.xaml.fallback";
constexpr DWORD kHideDelayMs = 450;
constexpr DWORD kCheckDelayMs = 5000;

bool PreHide(std::wstring_view id, const TransparencySettings& settings) noexcept
{
    if (!settings.applyToSecondary)
    {
        return false;
    }
    const bool capsule = settings.shape != TaskbarShape::FullWidth;
    const auto desktop = settings.EffectFor(contracts::settings::TaskbarState::Desktop);
    return (id == rules::kRuleIdBackgroundFill && (capsule || desktop.type != TaskbarEffect::SystemDefault)) ||
           ((id == rules::kRuleIdBackgroundStroke || id == rules::kRuleIdScreenEdgeStroke) &&
            (capsule || settings.hideBorder));
}

Part Identify(std::wstring_view id) noexcept
{
    if (id == rules::kRuleIdBackgroundFill)
    {
        return Part::Fill;
    }
    if ((id == rules::kRuleIdBackgroundStroke || id == rules::kRuleIdScreenEdgeStroke))
    {
        return Part::Stroke;
    }
    return id == rules::kRuleIdIconContainer ? Part::Icons : Part::Tray;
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

RECT IslandBounds(HWND island, UINT dpi) noexcept
{
    const auto previous = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    GP_SCOPE_EXIT
    {
        if (previous)
        {
            ::SetThreadDpiAwarenessContext(previous);
        }
    };
    RECT bounds{};
    (void)::GetClientRect(island, &bounds);
    const int scale = static_cast<int>(dpi ? dpi : 96U);
    return {0, 0, ::MulDiv(bounds.right, 96, scale), ::MulDiv(bounds.bottom, 96, scale)};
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
    ElementHandle container = 0;
    RECT content{};
    RECT rendered{};
    bool hovered = false;
    bool failed = false;
    bool removed = false;
    bool ready = false;
    std::shared_ptr<void> bounds;
    uint64_t boundsGeneration = 0;
    EngineThread::TimerId hide = 0;
    std::unique_ptr<xaml::ElementBackdrop> backdrop;
    uint64_t generation = 0;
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
    uint64_t nextGeneration = 0;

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
        return {settings.shape,
                settings.EffectFor(contracts::settings::TaskbarState::Desktop),
                settings.capsule,
                {settings.transitionMs},
                settings.hideBorder};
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

    void Sync(const Host& target)
    {
        const auto appearance = Current(target.monitor);
        if (appearance.shape == TaskbarShape::FullWidth || appearance.phase == Phase::Contract)
        {
            return;
        }
        const auto previous = ::SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        GP_SCOPE_EXIT
        {
            if (previous)
            {
                ::SetThreadDpiAwarenessContext(previous);
            }
        };
        POINT origin{};
        if (!::ClientToScreen(target.island, &origin))
        {
            return;
        }
        const UINT dpi = ::GetDpiForWindow(target.island);
        std::array<RECT, 2> rects{};
        size_t count = 0;
        bool icons = false;
        for (const auto& [handle, entry] : entries)
        {
            if (target.window != entry.host.window)
            {
                continue;
            }
            if (entry.failed)
            {
                icons = false;
                break;
            }
            if (!entry.backdrop || count == rects.size())
            {
                continue;
            }
            // 隐藏的托盘仍需保留自身热区，否则窗口裁剪后收不到 PointerEntered。
            const auto& rect =
                entry.part == Part::Tray && !entry.hovered && appearance.shape == TaskbarShape::CapsuleDock
                    ? entry.content
                    : entry.rendered;
            if (!::IsRectEmpty(&rect))
            {
                rects[count++] = detail::PhysicalBounds(rect, origin, dpi);
                icons |= entry.part == Part::Icons;
            }
        }
        // 主图标尚未完成首帧布局时不可仅留下托盘区域。
        const auto active = std::span<const RECT>(rects).first(icons ? count : 0U);
        (void)accent.UpdateRegion(target.window, active, appearance.metrics.cornerRadius);
    }

    void Paint(Entry& entry, const Appearance& appearance, bool layoutOnly = false)
    {
        if (!entry.backdrop)
        {
            return;
        }
        const bool visible =
            entry.part == Part::Icons || appearance.shape == TaskbarShape::SegmentedCapsule || entry.hovered;
        const auto dpi = ::GetDpiForWindow(entry.host.island);
        if (appearance.phase == Phase::Expand)
        {
            if (entry.part == Part::Tray)
            {
                const xaml::PropertyAction fade[]{{PropertyId::Opacity, 0.0}};
                (void)entry.backdrop->Update(fade, appearance.transition);
            }
            else
            {
                const auto full = detail::FullWidthBackdrop(IslandBounds(entry.host.island, dpi), appearance, dpi);
                (void)entry.backdrop->Update(full, appearance.transition);
            }
            return;
        }
        auto actions = detail::BackdropActions(entry.content, appearance, visible, dpi);
        if (actions.empty())
        {
            entry.rendered = {};
            const xaml::PropertyAction hide[]{{PropertyId::Opacity, 0.0}};
            (void)entry.backdrop->Update(hide, {});
        }
        else
        {
            if (layoutOnly)
            {
                std::erase_if(actions, [](const auto& action) {
                    return action.property != PropertyId::Width && action.property != PropertyId::Height &&
                           action.property != PropertyId::Margin && action.property != PropertyId::CornerRadius;
                });
            }
            (void)entry.backdrop->Update(actions, appearance.transition);
        }
    }

    void Hover(ElementHandle handle, uint64_t generation, bool inside, bool expired = false)
    {
        const auto it = entries.find(handle);
        if (it == entries.end() || it->second.generation != generation)
        {
            return;
        }
        auto& entry = it->second;
        const auto appearance = Current(entry.host.monitor);
        if (entry.hide)
        {
            (void)thread.Cancel(std::exchange(entry.hide, 0));
        }
        if (entry.hovered == inside)
        {
            return;
        }
        if (!inside && !expired && appearance.shape == TaskbarShape::CapsuleDock)
        {
            entry.hide = thread.PostDelayed(
                [weak = weak_from_this(), handle, generation] {
                    if (auto state = weak.lock(); state && !state->stopped)
                    {
                        state->Hover(handle, generation, false, true);
                    }
                },
                kHideDelayMs);
            if (entry.hide)
            {
                return;
            }
        }
        entry.hovered = inside;
        if (appearance.shape == TaskbarShape::CapsuleDock)
        {
            const auto actions = detail::ElementActions(entry.part, appearance, inside, entry.container != 0);
            (void)engine.SetElementValues(entry.owner, entry.id, handle, actions, appearance.transition);
            const xaml::PropertyAction opacity[]{{PropertyId::Opacity, inside ? 1.0 : 0.0}};
            (void)entry.backdrop->Update(opacity, appearance.transition);
            Sync(entry.host);
        }
    }

    void Clear(Entry& entry, TransitionSpec transition) noexcept
    {
        if (entry.hide)
        {
            (void)thread.Cancel(std::exchange(entry.hide, 0));
        }
        if (entry.backdrop)
        {
            entry.backdrop->Remove(transition);
            entry.backdrop.reset();
        }
        entry.hovered = false;
        entry.rendered = {};
        entry.generation = 0;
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
        // 主备规则共享 ID。未解析宿主的命中、已移除元素和仍在等待 UI 创建的衬底都不能解除降级。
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
        Clear(entry, {});
        entry.failed = true;
        // UI 线程异步创建衬底可能失败。撤销源元素的隐藏并放开整个窗口，避免托盘失去入口。
        (void)engine.SetElementValues(entry.owner, entry.id, handle, {});
        Sync(entry.host);
        context.LogWarn("XAML element {} unavailable: 0x{:08X}", handle, static_cast<DWORD>(hr));
        ReportFailure(hr);
    }

    HRESULT Render(ElementHandle handle, Entry& entry, TransitionSpec transition)
    {
        entry.failed = false;
        auto appearance = Current(entry.host.monitor);
        appearance.transition = transition;
        const auto actions = detail::ElementActions(entry.part, appearance, entry.hovered, entry.container != 0);
        RETURN_IF_FAILED(engine.SetElementValues(entry.owner, entry.id, handle, actions, appearance.transition));
        if (entry.part == Part::Fill || entry.part == Part::Stroke)
        {
            entry.ready = true;
            return S_OK;
        }
        if (appearance.shape == TaskbarShape::FullWidth && appearance.phase != Phase::Expand)
        {
            Clear(entry, appearance.transition);
            entry.ready = true;
            return S_OK;
        }
        if (!entry.backdrop)
        {
            entry.ready = false;
            const auto node = host.Mirror().Find(handle);
            RETURN_HR_IF(E_NOT_SET, !node);
            const auto container = entry.container ? host.Mirror().Find(entry.container) : std::nullopt;
            RETURN_HR_IF(E_NOT_SET, entry.container && !container);
            auto backdrop = std::make_unique<xaml::ElementBackdrop>();
            const auto generation = ++nextGeneration;
            auto weak = weak_from_this();
            xaml::ElementBackdrop::HoverCallback hover;
            if (entry.part == Part::Tray)
            {
                hover = [weak, handle, generation](bool inside) {
                    if (auto state = weak.lock())
                    {
                        state->Post([=](State& current) { current.Hover(handle, generation, inside); });
                    }
                };
            }
            RETURN_IF_FAILED(backdrop->Bind(
                *node,
                [weak, generation](ElementHandle id, RECT rect) {
                    if (auto state = weak.lock())
                    {
                        state->Post([=](State& current) {
                            const auto item = current.entries.find(id);
                            if (item != current.entries.end() && item->second.generation == generation)
                            {
                                item->second.rendered = rect;
                                current.Sync(item->second.host);
                                if (!item->second.ready)
                                {
                                    item->second.ready = true;
                                    current.RecoverIfReady();
                                }
                            }
                        });
                    }
                },
                std::move(hover),
                [weak, handle, generation](HRESULT hr) {
                    if (auto state = weak.lock())
                    {
                        state->Post([=](State& current) {
                            const auto item = current.entries.find(handle);
                            if (item != current.entries.end() && item->second.generation == generation)
                            {
                                current.Unavailable(handle, hr);
                            }
                        });
                    }
                },
                container ? &*container : nullptr));
            entry.generation = generation;
            entry.backdrop = std::move(backdrop);
            // 仅首次创建衬底时设定全宽起点。反向动画由属性写入器从当前值接续。
            if (appearance.phase == Phase::Contract && entry.part == Part::Icons)
            {
                const auto dpi = ::GetDpiForWindow(entry.host.island);
                const auto full = detail::FullWidthBackdrop(IslandBounds(entry.host.island, dpi), appearance, dpi);
                RETURN_IF_FAILED(entry.backdrop->Update(full, {}));
            }
        }
        Paint(entry, appearance);
        return S_OK;
    }

    HRESULT UpdateBoundsWatch(ElementHandle handle, Entry& entry)
    {
        // 只监听最终接管的图标区和托盘。胶囊暂时展开时继续测量，便于还原时从最新尺寸收拢。
        if (settings.shape == TaskbarShape::FullWidth)
        {
            entry.bounds.reset();
            entry.boundsGeneration = 0;
            return S_OK;
        }
        if (entry.bounds || (entry.part != Part::Icons && entry.part != Part::Tray))
        {
            return S_OK;
        }
        entry.content = {};
        const auto generation = ++nextGeneration;
        entry.boundsGeneration = generation;
        return engine.ObserveElementBounds(
            handle,
            [weak = weak_from_this(), generation](ElementHandle id, RECT rect) {
                if (auto state = weak.lock())
                {
                    state->Post([=](State& current) { current.Measure(id, generation, rect); });
                }
            },
            entry.bounds);
    }

    void Measure(ElementHandle handle, uint64_t generation, RECT rect)
    {
        if (const auto it = entries.find(handle); it != entries.end() && it->second.boundsGeneration == generation)
        {
            auto& entry = it->second;
            if (!::EqualRect(&entry.content, &rect))
            {
                const bool layoutOnly = !::IsRectEmpty(&entry.content);
                entry.content = rect;
                auto appearance = Current(entry.host.monitor);
                // Margin 动画本身会触发布局。只记最新内容尺寸，交接时一次校正，
                // 不让每个 LayoutUpdated 重启动画或提前撤掉完成令牌。
                if (appearance.phase == Phase::Expand || (layoutOnly && appearance.phase == Phase::Contract))
                {
                    return;
                }
                if (!layoutOnly)
                {
                    appearance.transition = {};
                }
                Paint(entry, appearance, layoutOnly);
                if (entry.backdrop)
                {
                    Sync(entry.host);
                }
            }
        }
    }

    bool AcceptMatch(std::string_view owner, std::wstring_view id, ElementHandle handle)
    {
        return owner != kOwner || id != rules::kRuleIdSystemTray || context.Os().build != 26300U ||
               rules::IsSiblingTray(host.Mirror(), handle);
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
                    if (!AcceptMatch(owner, stat.id, handle))
                        continue;
                    const auto target = detail::ResolveHost(host.Mirror(), handle, hosts);
                    if (!target || (!target->primary && !settings.applyToSecondary) ||
                        std::ranges::any_of(matches, [&](const auto& item) {
                            return item.second.host.window == target->window && item.second.id == stat.id;
                        }))
                    {
                        // 早期 Add 可先于窗口枚举。未进入 entries 的预写也必须在失去接管资格时撤销。
                        if (owner == kOwner && (part == Part::Fill || part == Part::Stroke) &&
                            !entries.contains(handle) && (target || !keepUnresolved))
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

        // 只借用同一任务栏已匹配的图标容器，不能向 ContentPresenter 或虚拟化列表中插入子项。
        for (auto& [handle, match] : matches)
        {
            if (match.part != Part::Tray)
            {
                continue;
            }
            for (const auto parent : host.Mirror().Ancestors(handle))
            {
                const auto it = matches.find(parent);
                if (it != matches.end() && it->second.part == Part::Icons &&
                    it->second.host.window == match.host.window)
                {
                    match.container = parent;
                    break;
                }
            }
        }

        std::map<HWND, Host> dirty;
        for (auto current = entries.begin(); current != entries.end();)
        {
            auto& [handle, entry] = *current;
            const auto match = matches.find(handle);
            if (!entry.removed && match != matches.end() && match->second.owner == entry.owner &&
                match->second.id == entry.id && match->second.container == entry.container &&
                match->second.host.window == entry.host.window && match->second.host.island == entry.host.island &&
                match->second.host.monitor == entry.host.monitor)
            {
                ++current;
                continue;
            }
            Clear(entry, {});
            // Remove 已由 RuleStore 撤销。旧元素的迟到清理不能改写复用该句柄的新元素。
            if (!entry.removed)
            {
                (void)engine.SetElementValues(entry.owner, entry.id, handle, {}, {settings.transitionMs});
            }
            dirty[entry.host.window] = entry.host;
            current = entries.erase(current);
        }

        for (auto& [handle, match] : matches)
        {
            auto [it, added] = entries.try_emplace(handle, std::move(match));
            auto& entry = it->second;
            if (added || settingsChanged || (force && (!only || only == entry.host.monitor)))
            {
                const auto hr = UpdateBoundsWatch(handle, entry);
                if (FAILED(hr))
                {
                    Unavailable(handle, hr);
                    continue;
                }
            }
            // 已有显示器的形态和材质由过渡编排交接，尚无覆盖的元素直接跟随桌面设置。
            if (added || (force && (!only || only == entry.host.monitor)) ||
                (settingsChanged &&
                 (entry.part == Part::Stroke || (entry.part == Part::Fill && !overrides.contains(entry.host.monitor)))))
            {
                const auto hr = Render(handle, entry, added ? TransitionSpec{} : transition);
                if (hr == E_NOT_SET)
                {
                    entry.ready = false;
                }
                else if (FAILED(hr))
                {
                    Unavailable(handle, hr);
                }
                dirty[entry.host.window] = entry.host;
            }
        }
        for (const auto& target : hosts)
        {
            if ((target.primary || settings.applyToSecondary) &&
                (dirty.contains(target.window) || (force && (!only || only == target.monitor))))
            {
                Sync(target);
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
            it->second.bounds.reset();
            it->second.boundsGeneration = 0;
            it->second.generation = 0;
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
            const bool matched =
                std::ranges::any_of(rule.elements, [&](auto handle) { return AcceptMatch(kOwner, rule.id, handle); });
            if (!matched && (it == fallback.end() || !it->hits))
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
        const std::array selectors{fallback.backgroundFill, fallback.backgroundStroke, fallback.iconContainer,
                                   fallback.systemTray, fallback.screenEdgeStroke};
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
        for (auto& [handle, entry] : entries)
        {
            entry.bounds.reset();
            Clear(entry, transition);
        }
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
            if (rule.id == rules::kRuleIdBackgroundFill ||
                (rule.id == rules::kRuleIdBackgroundStroke || rule.id == rules::kRuleIdScreenEdgeStroke))
            {
                const auto actions =
                    PreHide(rule.id, settings) ? rule.actions : std::span<const xaml::PropertyAction>{};
                THROW_IF_FAILED(m_state->engine.SetDefaultActions(kOwner, rule.id, actions));
            }
        }
        m_state->settings = settings;
        // 同步刷新各显示器常驻外观中的过渡时长、胶囊参数与边框设置，确保 TransitionMs 变化立即生效。
        for (auto& [monitor, appearance] : m_state->overrides)
        {
            appearance.metrics = settings.capsule;
            appearance.transition = {settings.transitionMs};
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

HRESULT XamlBackground::SetAppearance(HMONITOR monitor, TaskbarShape effectiveShape, engine::dwm::WindowEffect effect,
                                      CapsuleMetrics metrics, TransitionSpec transition, Phase phase,
                                      TransitionExecutor::Completion completed) noexcept
try
{
    RETURN_HR_IF(E_NOT_VALID_STATE, !m_state);
    RETURN_HR_IF(E_INVALIDARG, !monitor || !contracts::settings::IsValidTaskbarShape(effectiveShape) ||
                                   !contracts::settings::IsValidTaskbarEffect(effect.type));
    // 没有交接回调时不会再收到 Normal，直接还原本地值，避免停在过渡用的 Opacity = 1。
    if (phase == Phase::Restore && !completed)
    {
        phase = Phase::Normal;
    }
    // 常驻目标只保存后续尺寸与悬停动画的时长。交接令牌仅属于本批 UI 写入。
    m_state->overrides[monitor] = {
        effectiveShape, effect, metrics, {m_state->settings.transitionMs}, m_state->settings.hideBorder, phase};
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
