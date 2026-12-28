#pragma once

#include <gp/engine/xaml/animation.h>
#include <gp/engine/xaml/rule.h>
#include <gp/engine/xaml/selector.h>

#include <functional>
#include <memory>

namespace gp::engine::xaml
{
class XamlHost;
namespace detail
{
struct IPropertyWriter;
struct EarlyTreeTest;
} // namespace detail

struct RuleHitCount
{
    std::string owner;
    std::wstring id;
    size_t hits;
};

struct RuleStats
{
    std::wstring id;
    size_t hits;
    std::vector<ElementHandle> elements;
};

/// 引擎线程串行使用，宿主须比本对象长寿。输入的字符串和动作均在调用期间复制。
class RuleEngine final : private base::core::NonMovable
{
  public:
    using BoundsCallback = std::function<void(ElementHandle, RECT)>;

    explicit RuleEngine(XamlHost& host, uint32_t build);
    ~RuleEngine() noexcept;

    /// 同一 owner 再次应用时替换原规则集。无效选择器不会撤销原规则。
    HRESULT ApplyRuleSet(std::string_view owner, std::span<const ElementRule> rules) noexcept;
    /// 只替换后续新命中的默认动作，空列表取消预写。现有命中、属性层与原值快照不变。
    HRESULT SetDefaultActions(std::string_view owner, std::wstring_view ruleId,
                              std::span<const PropertyAction> actions) noexcept;
    /// 只更新给定动作，保留其余值和当前命中集。
    HRESULT UpdateValues(std::string_view owner, std::wstring_view ruleId,
                         std::span<const PropertyAction> actions) noexcept;
    /// 过渡仅用于本次更新，新命中的元素直接使用目标值。
    HRESULT UpdateValues(std::string_view owner, std::wstring_view ruleId, std::span<const PropertyAction> actions,
                         TransitionSpec transition) noexcept;
    /// 仅替换指定命中元素的动作。省略的属性恢复下层值，不改变其他命中或规则默认动作。
    HRESULT SetElementValues(std::string_view owner, std::wstring_view ruleId, ElementHandle handle,
                             std::span<const PropertyAction> actions, TransitionSpec transition = {}) noexcept;
    /// 回调在元素的 UI 线程上执行，矩形相对 XAML 根，以 DIP 为单位。
    HRESULT ObserveElementBounds(std::string_view owner, std::wstring_view selector, BoundsCallback callback) noexcept;
    /// 仅监听已选定的元素。调用方在元素移除或不再需要布局时释放令牌。
    HRESULT ObserveElementBounds(ElementHandle handle, BoundsCallback callback, std::shared_ptr<void>& token) noexcept;
    HRESULT RemoveRuleSet(std::string_view owner) noexcept;
    /// 同时适用于回到下层规则以及恢复原始本地值。
    HRESULT RemoveRuleSet(std::string_view owner, TransitionSpec transition) noexcept;
    [[nodiscard]] std::vector<RuleStats> Stats(std::string_view owner) const;
    [[nodiscard]] std::vector<RuleHitCount> AllHitCounts() const;

  private:
    friend struct detail::EarlyTreeTest;
    RuleEngine(XamlHost& host, uint32_t build, std::unique_ptr<detail::IPropertyWriter> writer);
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace gp::engine::xaml
