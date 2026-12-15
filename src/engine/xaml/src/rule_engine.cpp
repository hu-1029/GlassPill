#include <gp/engine/xaml/rule_engine.h>

#include "rule_store.h"

#include <wil/result.h>

#include <utility>

namespace gp::engine::xaml
{
struct RuleEngine::Impl
{
    explicit Impl(XamlHost& host, uint32_t build) : store(host.Mirror(), build, *writer)
    {
        subscription = host.Subscribe([this](const TreeChange& change) { store.OnChange(change); });
        THROW_HR_IF(E_FAIL, !subscription);
    }

    // 先退订再撤销属性，最后释放写入器。
    std::unique_ptr<detail::IPropertyWriter> writer = detail::MakePropertyWriter();
    detail::RuleStore store;
    XamlHost::Subscription subscription;
};

RuleEngine::RuleEngine(XamlHost& host, uint32_t build) : m_impl(std::make_unique<Impl>(host, build)) {}
RuleEngine::~RuleEngine() noexcept = default;

HRESULT RuleEngine::ApplyRuleSet(std::string_view owner, std::span<const ElementRule> rules) noexcept
try
{
    return m_impl->store.Apply(owner, rules);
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
    return m_impl->store.Update(owner, ruleId, actions, transition);
}
CATCH_RETURN()

HRESULT RuleEngine::ObserveElementBounds(std::string_view owner, std::wstring_view selector,
                                         BoundsCallback callback) noexcept
try
{
    return m_impl->store.Observe(owner, selector, std::move(callback));
}
CATCH_RETURN()

HRESULT RuleEngine::RemoveRuleSet(std::string_view owner) noexcept
{
    return RemoveRuleSet(owner, {});
}

HRESULT RuleEngine::RemoveRuleSet(std::string_view owner, TransitionSpec transition) noexcept
{
    return m_impl->store.Remove(owner, transition);
}

std::vector<RuleStats> RuleEngine::Stats(std::string_view owner) const
{
    return m_impl->store.Stats(owner);
}
} // namespace gp::engine::xaml
