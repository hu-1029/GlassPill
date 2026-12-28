#include <gp/engine/xaml/rule_engine.h>

#include "rule_store.h"
#include "tree_session.h"

#include <wil/result.h>

#include <algorithm>
#include <utility>

namespace gp::engine::xaml
{
struct RuleEngine::Impl
{
    Impl(XamlHost& host, uint32_t build, std::unique_ptr<detail::IPropertyWriter> propertyWriter)
        : tree(host.State()), writer(std::move(propertyWriter)), store(tree.mirror, build, *writer)
    {
        const std::lock_guard guard(tree.rulesMutex);
        tree.stores.push_back(&store);
    }

    ~Impl() noexcept
    {
        const std::lock_guard guard(tree.rulesMutex);
        std::erase(tree.stores, &store);
    }

    // 先退订再撤销属性，最后释放写入器。
    detail::TreeState& tree;
    std::unique_ptr<detail::IPropertyWriter> writer;
    detail::RuleStore store;
};

RuleEngine::RuleEngine(XamlHost& host, uint32_t build) : RuleEngine(host, build, detail::MakePropertyWriter()) {}
RuleEngine::RuleEngine(XamlHost& host, uint32_t build, std::unique_ptr<detail::IPropertyWriter> writer)
    : m_impl(std::make_unique<Impl>(host, build, std::move(writer)))
{
}
RuleEngine::~RuleEngine() noexcept = default;

HRESULT RuleEngine::ApplyRuleSet(std::string_view owner, std::span<const ElementRule> rules) noexcept
try
{
    const std::lock_guard guard(m_impl->tree.rulesMutex);
    return m_impl->store.Apply(owner, rules);
}
CATCH_RETURN()

HRESULT RuleEngine::SetDefaultActions(std::string_view owner, std::wstring_view ruleId,
                                      std::span<const PropertyAction> actions) noexcept
try
{
    const std::lock_guard guard(m_impl->tree.rulesMutex);
    return m_impl->store.SetDefaultActions(owner, ruleId, actions);
}
CATCH_RETURN()

HRESULT RuleEngine::UpdateValues(std::string_view owner, std::wstring_view ruleId,
                                 std::span<const PropertyAction> actions) noexcept
{
    return UpdateValues(owner, ruleId, actions, {});
}

HRESULT RuleEngine::UpdateValues(std::string_view owner, std::wstring_view ruleId,
                                 std::span<const PropertyAction> actions, TransitionSpec transition) noexcept
try
{
    const std::lock_guard guard(m_impl->tree.rulesMutex);
    return m_impl->store.Update(owner, ruleId, actions, transition);
}
CATCH_RETURN()

HRESULT RuleEngine::SetElementValues(std::string_view owner, std::wstring_view ruleId, ElementHandle handle,
                                     std::span<const PropertyAction> actions, TransitionSpec transition) noexcept
try
{
    const std::lock_guard guard(m_impl->tree.rulesMutex);
    return m_impl->store.SetElementValues(owner, ruleId, handle, actions, transition);
}
CATCH_RETURN()

HRESULT RuleEngine::ObserveElementBounds(std::string_view owner, std::wstring_view selector,
                                         BoundsCallback callback) noexcept
try
{
    const std::lock_guard guard(m_impl->tree.rulesMutex);
    return m_impl->store.Observe(owner, selector, std::move(callback));
}
CATCH_RETURN()

HRESULT RuleEngine::ObserveElementBounds(ElementHandle handle, BoundsCallback callback,
                                         std::shared_ptr<void>& token) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, !handle || !callback || token);
    const auto node = m_impl->tree.mirror.Find(handle);
    RETURN_HR_IF(E_NOT_SET, !node);
    token = m_impl->writer->Observe(*node, std::move(callback));
    return token ? S_OK : E_NOINTERFACE;
}
CATCH_RETURN()

HRESULT RuleEngine::RemoveRuleSet(std::string_view owner) noexcept
{
    return RemoveRuleSet(owner, {});
}

HRESULT RuleEngine::RemoveRuleSet(std::string_view owner, TransitionSpec transition) noexcept
{
    const std::lock_guard guard(m_impl->tree.rulesMutex);
    return m_impl->store.Remove(owner, transition);
}

std::vector<RuleHitCount> RuleEngine::AllHitCounts() const
{
    const std::lock_guard guard(m_impl->tree.rulesMutex);
    return m_impl->store.AllHitCounts();
}

std::vector<RuleStats> RuleEngine::Stats(std::string_view owner) const
{
    const std::lock_guard guard(m_impl->tree.rulesMutex);
    return m_impl->store.Stats(owner);
}
} // namespace gp::engine::xaml
