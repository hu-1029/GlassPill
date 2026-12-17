#pragma once

#include "rule_store.h"

#include <utility>

namespace gp::engine::xaml::test
{
using Id = PropertyId;
using Key = std::pair<ElementHandle, Id>;

struct FakeWriter final : detail::IPropertyWriter
{
    struct Target final : detail::PropertyBinding
    {
        Target(FakeWriter& source, Key target) : writer(source), key(target) {}
        FakeWriter& writer;
        Key key;

        HRESULT Run(std::function<void()> task) override
        {
            if (writer.defer)
            {
                writer.queue.push_back(std::move(task));
            }
            else
            {
                task();
            }
            return S_OK;
        }

        Original ReadLocalValue() override
        {
            ++writer.reads[key];
            const auto it = writer.values.find(key);
            return {it == writer.values.end(), it == writer.values.end() ? nullptr : it->second};
        }

        void SetValue(const PropertyValue& value, TransitionSpec transition) override
        {
            writer.transitions[key] = transition;
            ++writer.writes;
            writer.values[key] = std::make_shared<PropertyValue>(value);
        }

        void SetLocalValue(const std::shared_ptr<void>& original, TransitionSpec transition) override
        {
            writer.transitions[key] = transition;
            writer.restored.push_back(key);
            writer.values[key] = std::static_pointer_cast<PropertyValue>(original);
        }

        void ClearValue(TransitionSpec transition) override
        {
            writer.transitions[key] = transition;
            writer.cleared.push_back(key);
            writer.values.erase(key);
        }
    };

    struct Watch
    {
        ElementHandle handle;
        RuleEngine::BoundsCallback notify;
    };

    std::map<Key, std::shared_ptr<PropertyValue>> values;
    std::map<Key, size_t> reads;
    std::map<Key, TransitionSpec> transitions;
    std::vector<Key> restored;
    std::vector<Key> cleared;
    std::map<ElementHandle, std::weak_ptr<Watch>> watches;
    int writes = 0;
    bool defer = false;
    std::vector<std::function<void()>> queue;

    std::shared_ptr<detail::PropertyBinding> Open(const ElementNode& node, Id property) override
    {
        if (property == Id::Fill && node.type == L"Grid")
        {
            return {};
        }
        return std::make_shared<Target>(*this, Key{node.handle, property});
    }

    std::shared_ptr<void> Observe(const ElementNode& node, RuleEngine::BoundsCallback callback) override
    {
        auto watch = std::make_shared<Watch>(Watch{node.handle, std::move(callback)});
        watches[node.handle] = watch;
        return watch;
    }

    double Number(ElementHandle handle, Id property)
    {
        return std::get<double>(*values.at({handle, property}));
    }
};
} // namespace gp::engine::xaml::test
