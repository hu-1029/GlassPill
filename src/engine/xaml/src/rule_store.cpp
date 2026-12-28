#include "rule_store.h"

#include <gp/base/log/log.h>
#include <gp/engine/runtime/unload_scope.h>
#include <gp/engine/safety/guarded_call.h>

#include "selector_match.h"
#include "transition.h"

#include <wil/result.h>

#include <algorithm>
#include <utility>

namespace gp::engine::xaml::detail
{
namespace
{
template <class F> void Visit(const ElementMirror& mirror, std::vector<ElementHandle> handles, F visit)
{
    for (size_t i = 0; i < handles.size(); ++i)
    {
        if (const auto node = mirror.Find(handles[i]))
        {
            handles.insert(handles.end(), node->children.begin(), node->children.end());
            visit(*node);
        }
    }
}

bool Compatible(const PropertyAction& action) noexcept
{
    const auto& value = action.value;
    switch (action.property)
    {
    case PropertyId::Opacity:
    case PropertyId::Width:
    case PropertyId::Height:
        return std::holds_alternative<double>(value);
    case PropertyId::Visibility:
        return std::holds_alternative<bool>(value);
    case PropertyId::Background:
    case PropertyId::BorderBrush:
    case PropertyId::Fill:
        return std::holds_alternative<base::config::Color>(value) ||
               std::holds_alternative<HostBackdropAcrylicSpec>(value);
    case PropertyId::Padding:
    case PropertyId::Margin:
    case PropertyId::BorderThickness:
        return std::holds_alternative<Thickness>(value);
    case PropertyId::CornerRadius:
        return std::holds_alternative<CornerRadius>(value);
    case PropertyId::HorizontalAlignment:
        return std::holds_alternative<int32_t>(value);
    default:
        return false;
    }
}
} // namespace

HRESULT PropertyBinding::Write(const PropertyAction& action, TransitionSpec transition, InlineWrites* writes,
                               ElementRule::WriteObserver onWritten) noexcept
try
{
    auto task = [self = shared_from_this(), action, transition, onWritten] {
        if (!self->m_removed.load())
        {
            if (!self->m_original)
            {
                self->m_original = self->ReadLocalValue();
            }
            self->SetValue(action.value, transition);
            if (onWritten)
            {
                onWritten(action.property, action.value);
            }
        }
    };
    if (writes)
    {
        writes->emplace_back(std::move(task));
        return S_OK;
    }
    return Run(std::move(task));
}
CATCH_RETURN()

void PropertyBinding::Restore(TransitionSpec transition) noexcept
{
    const HRESULT hr = safety::GuardedCall("xaml.restore", [&] {
        return Run([self = shared_from_this(), transition] {
            // 即使目标已销毁或还原抛出异常，原值也在本次 UI 任务结束时释放。
            const auto original = std::exchange(self->m_original, std::nullopt);
            if (self->m_removed.load())
            {
                self->CancelAnimation();
            }
            else if (original)
            {
                if (original->unset)
                {
                    self->ClearValue(transition);
                }
                else
                {
                    self->SetLocalValue(original->local, transition);
                }
            }
        });
    });
    if (FAILED(hr))
    {
        runtime::UnloadScope::Fail(hr);
        GP_LOG_WARN("xaml", "Restore failed: 0x{:08X}", static_cast<DWORD>(hr));
    }
}

RuleStore::RuleStore(ElementMirror& mirror, uint32_t build, IPropertyWriter& writer)
    : m_mirror(mirror), m_build(build), m_writer(writer)
{
}

RuleStore::~RuleStore() noexcept
{
    m_observers.clear();
    for (auto it = m_order.rbegin(); it != m_order.rend(); ++it)
    {
        m_slots.at(*it).binding->Restore();
    }
}

HRESULT RuleStore::Apply(std::string_view owner, std::span<const ElementRule> rules)
{
    RETURN_HR_IF(E_INVALIDARG, owner.empty());
    std::list<Rule> parsed;
    for (const auto& input : rules)
    {
        RETURN_HR_IF(E_INVALIDARG, input.id.empty() || (input.maxBuild && input.minBuild > input.maxBuild) ||
                                       std::ranges::find(parsed, input.id, &Rule::id) != parsed.end());
        auto selector = ParseSelector(input.selector);
        RETURN_IF_FAILED(selector.Error());
        const bool enabled = m_build >= input.minBuild && (!input.maxBuild || m_build <= input.maxBuild);
        parsed.push_back({std::string(owner),
                          std::wstring(input.id),
                          std::move(selector).Value(),
                          enabled,
                          {input.actions.begin(), input.actions.end()},
                          {},
                          input.onWritten,
                          input.onMatched});
    }

    // 解析完整成功才替换，独立注册的布局监听在显式 Remove 时才撤销。
    Revert(owner);
    std::erase_if(m_rules, [&](const Rule& rule) { return rule.owner == owner; });
    if (!parsed.empty())
    {
        const auto first = parsed.begin();
        m_rules.splice(m_rules.end(), parsed);
        Visit(m_mirror, m_mirror.Roots(), [&](const ElementNode& node) {
            for (auto it = first; it != m_rules.end(); ++it)
            {
                Match(*it, node);
            }
        });
    }
    return S_OK;
}

HRESULT RuleStore::SetDefaultActions(std::string_view owner, std::wstring_view id,
                                     std::span<const PropertyAction> actions)
{
    const auto rule =
        std::ranges::find_if(m_rules, [&](const Rule& item) { return item.owner == owner && item.id == id; });
    RETURN_HR_IF(E_NOT_SET, rule == m_rules.end());
    RETURN_HR_IF(E_INVALIDARG, !std::ranges::all_of(actions, Compatible));
    rule->actions.assign(actions.begin(), actions.end());
    return S_OK;
}

HRESULT RuleStore::Update(std::string_view owner, std::wstring_view id, std::span<const PropertyAction> actions,
                          TransitionSpec transition)
{
    for (auto& rule : m_rules)
    {
        if (rule.owner != owner || rule.id != id)
        {
            continue;
        }
        for (const auto& action : actions)
        {
            if (!Compatible(action))
            {
                GP_LOG_WARN("xaml", "Invalid property update: {}", static_cast<int>(action.property));
                continue;
            }
            std::erase_if(rule.actions, [&](const auto& old) { return old.property == action.property; });
            rule.actions.push_back(action);
            for (auto handle : rule.hits)
            {
                if (const auto node = m_mirror.Find(handle))
                {
                    Write(rule, *node, action, transition);
                }
            }
        }
        return S_OK;
    }
    return E_NOT_SET;
}

HRESULT RuleStore::SetElementValues(std::string_view owner, std::wstring_view id, ElementHandle handle,
                                    std::span<const PropertyAction> actions, TransitionSpec transition)
{
    const auto rule = std::ranges::find_if(
        m_rules, [&](const Rule& item) { return item.owner == owner && item.id == id && item.hits.contains(handle); });
    RETURN_HR_IF(E_NOT_SET, rule == m_rules.end());
    const auto node = m_mirror.Find(handle);
    RETURN_HR_IF(E_NOT_SET, !node);
    RETURN_HR_IF(E_INVALIDARG, !std::ranges::all_of(actions, Compatible));
    Revert(owner, &*rule, handle, transition, actions);
    for (const auto& action : actions)
    {
        Write(*rule, *node, action, transition);
    }
    return S_OK;
}

HRESULT RuleStore::Observe(std::string_view owner, std::wstring_view selector, RuleEngine::BoundsCallback callback)
{
    RETURN_HR_IF(E_INVALIDARG, owner.empty() || !callback);
    auto parsed = ParseSelector(selector);
    RETURN_IF_FAILED(parsed.Error());
    auto& observer =
        m_observers.emplace_back(Observer{std::string(owner), std::move(parsed).Value(), std::move(callback), {}});
    Visit(m_mirror, m_mirror.Roots(), [&](const ElementNode& node) { Match(observer, node); });
    return S_OK;
}

void RuleStore::Match(Observer& observer, const ElementNode& node)
{
    if (!MatchesNode(observer.selector, node, m_mirror))
    {
        observer.tokens.erase(node.handle);
    }
    else if (!observer.tokens.contains(node.handle))
    {
        const HRESULT hr = safety::GuardedCall("xaml.observe", [&]() -> HRESULT {
            auto token = m_writer.Observe(node, observer.callback);
            RETURN_HR_IF(E_NOINTERFACE, !token);
            observer.tokens.emplace(node.handle, std::move(token));
            return S_OK;
        });
        if (FAILED(hr))
        {
            GP_LOG_WARN("xaml", "Cannot observe element {}", node.handle);
        }
    }
}

void RuleStore::Match(Rule& rule, const ElementNode& node, InlineWrites* writes)
{
    if (!rule.enabled)
    {
        return;
    }
    if (MatchesNode(rule.selector, node, m_mirror))
    {
        if (rule.hits.insert(node.handle).second)
        {
            if (rule.onMatched)
            {
                rule.onMatched();
            }
            for (const auto& action : rule.actions)
            {
                Write(rule, node, action, {}, writes);
            }
        }
    }
    else if (rule.hits.erase(node.handle))
    {
        Revert(rule.owner, &rule, node.handle);
    }
}

void RuleStore::Write(const Rule& rule, const ElementNode& node, const PropertyAction& action,
                      TransitionSpec transition, InlineWrites* writes)
{
    const Key key{node.handle, action.property};
    const auto hr = safety::GuardedCall("xaml.write", [&]() -> HRESULT {
        RETURN_HR_IF(E_INVALIDARG, !Compatible(action));
        auto it = m_slots.find(key);
        if (it == m_slots.end())
        {
            auto binding = m_writer.Open(node, action.property);
            RETURN_HR_IF(E_NOINTERFACE, !binding);
            it = m_slots.emplace(key, Slot{std::move(binding), {}}).first;
            try
            {
                m_order.push_back(key);
            }
            catch (...)
            {
                m_slots.erase(it);
                throw;
            }
        }
        auto& slot = it->second;
        // 先分配记录，避免写入成功后无法记住还原所需的层次。
        slot.layers.push_back({&rule, action.value});
        const HRESULT result =
            slot.binding->Write(action, ForProperty(action.property, transition), writes, rule.onWritten);
        if (FAILED(result))
        {
            slot.layers.pop_back();
            return result;
        }
        const auto last = slot.layers.end() - 1;
        const auto old = std::find_if(slot.layers.begin(), last, [&](const Layer& item) { return item.rule == &rule; });
        if (old != last)
        {
            slot.layers.erase(old);
        }
        return S_OK;
    });
    if (FAILED(hr))
    {
        GP_LOG_WARN("xaml", "Skipped property {} on element {}: 0x{:08X}", static_cast<int>(action.property),
                    node.handle, static_cast<DWORD>(hr));
    }
}

void RuleStore::Revert(std::string_view owner, const Rule* rule, ElementHandle handle, TransitionSpec transition,
                       std::span<const PropertyAction> retained) noexcept
{
    // 同一属性只保存一次原值。若还有其他所有者，恢复其最近写入而不触碰原始快照。
    for (auto it = m_order.rbegin(); it != m_order.rend(); ++it)
    {
        if ((handle && it->first != handle) ||
            std::ranges::find(retained, it->second, &PropertyAction::property) != retained.end())
        {
            continue;
        }
        auto& slot = m_slots.at(*it);
        const auto previous = slot.layers.empty() ? nullptr : slot.layers.back().rule;
        std::erase_if(slot.layers,
                      [&](const Layer& layer) { return rule ? layer.rule == rule : layer.rule->owner == owner; });
        if (slot.layers.empty())
        {
            slot.binding->Restore(ForProperty(it->second, transition));
            m_slots.erase(*it);
        }
        else if (slot.layers.back().rule != previous)
        {
            (void)slot.binding->Write({it->second, slot.layers.back().value}, ForProperty(it->second, transition));
        }
    }
    std::erase_if(m_order, [&](const Key& key) { return !m_slots.contains(key); });
}

HRESULT RuleStore::Remove(std::string_view owner, TransitionSpec transition) noexcept
{
    const auto observers =
        std::erase_if(m_observers, [&](const Observer& observer) { return observer.owner == owner; });
    Revert(owner, nullptr, 0, transition);
    const auto rules = std::erase_if(m_rules, [&](const Rule& rule) { return rule.owner == owner; });
    return observers || rules ? S_OK : S_FALSE;
}

std::vector<RuleHitCount> RuleStore::AllHitCounts() const
{
    std::vector<RuleHitCount> result;
    result.reserve(m_rules.size());
    for (const auto& rule : m_rules)
        result.push_back({rule.owner, rule.id, rule.hits.size()});
    return result;
}

std::vector<RuleStats> RuleStore::Stats(std::string_view owner) const
{
    std::vector<RuleStats> result;
    for (const auto& rule : m_rules)
    {
        if (rule.owner == owner)
        {
            result.push_back({rule.id, rule.hits.size(), {rule.hits.begin(), rule.hits.end()}});
        }
    }
    return result;
}

void RuleStore::OnChange(const TreeChange& change, InlineWrites* writes)
{
    if (change.kind == TreeChange::Kind::Remove)
    {
        for (auto& observer : m_observers)
        {
            observer.tokens.erase(change.handle);
        }
        for (auto& rule : m_rules)
        {
            rule.hits.erase(change.handle);
        }
        std::erase_if(m_order, [&](const Key& key) {
            if (key.first != change.handle)
            {
                return false;
            }
            m_slots.at(key).binding->Discard();
            m_slots.erase(key);
            return true;
        });
        return;
    }

    // 父节点可能晚于子节点到达，重新挂载也会改变整棵子树的祖先匹配。
    Visit(m_mirror, {change.handle}, [&](const ElementNode& node) {
        for (auto& rule : m_rules)
        {
            Match(rule, node, writes && node.threadId == ::GetCurrentThreadId() ? writes : nullptr);
        }
        for (auto& observer : m_observers)
        {
            Match(observer, node);
        }
    });
}
} // namespace gp::engine::xaml::detail
