#pragma once

#include <gp/engine/xaml/xaml_host.h>

#include "property_writer.h"

#include <list>
#include <map>
#include <set>

namespace gp::engine::xaml::detail
{
class RuleStore final : private base::core::NonMovable
{
  public:
    RuleStore(ElementMirror& mirror, uint32_t build, IPropertyWriter& writer);
    ~RuleStore() noexcept;

    HRESULT Apply(std::string_view owner, std::span<const ElementRule> rules);
    HRESULT SetDefaultActions(std::string_view owner, std::wstring_view id, std::span<const PropertyAction> actions);
    HRESULT Update(std::string_view owner, std::wstring_view id, std::span<const PropertyAction> actions,
                   TransitionSpec transition = {});
    HRESULT Observe(std::string_view owner, std::wstring_view selector, RuleEngine::BoundsCallback callback);
    HRESULT SetElementValues(std::string_view owner, std::wstring_view id, ElementHandle handle,
                             std::span<const PropertyAction> actions, TransitionSpec transition);
    HRESULT Remove(std::string_view owner, TransitionSpec transition = {}) noexcept;
    std::vector<RuleStats> Stats(std::string_view owner) const;
    [[nodiscard]] std::vector<RuleHitCount> AllHitCounts() const;
    void OnChange(const TreeChange& change, InlineWrites* writes = nullptr);

  private:
    struct Rule
    {
        std::string owner;
        std::wstring id;
        Selector selector;
        bool enabled;
        std::vector<PropertyAction> actions;
        std::set<ElementHandle> hits;
        ElementRule::WriteObserver onWritten;
        ElementRule::MatchObserver onMatched;
    };

    struct Observer
    {
        std::string owner;
        Selector selector;
        RuleEngine::BoundsCallback callback;
        std::map<ElementHandle, std::shared_ptr<void>> tokens;
    };

    struct Layer
    {
        const Rule* rule;
        PropertyValue value;
    };

    using Key = std::pair<ElementHandle, PropertyId>;
    struct Slot
    {
        std::shared_ptr<PropertyBinding> binding;
        std::vector<Layer> layers;
    };

    void Match(Rule& rule, const ElementNode& node, InlineWrites* writes = nullptr);
    void Match(Observer& observer, const ElementNode& node);
    void Write(const Rule& rule, const ElementNode& node, const PropertyAction& action, TransitionSpec transition = {},
               InlineWrites* writes = nullptr);
    void Revert(std::string_view owner, const Rule* rule = nullptr, ElementHandle handle = 0,
                TransitionSpec transition = {}, std::span<const PropertyAction> retained = {}) noexcept;

    ElementMirror& m_mirror;
    uint32_t m_build;
    IPropertyWriter& m_writer;
    std::list<Rule> m_rules;
    std::list<Observer> m_observers;
    std::map<Key, Slot> m_slots;
    std::vector<Key> m_order;
};
} // namespace gp::engine::xaml::detail
