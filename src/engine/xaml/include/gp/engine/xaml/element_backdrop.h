#pragma once

#include <gp/engine/xaml/rule_engine.h>

namespace gp::engine::xaml
{
/// 在元素或指定祖先所在的 Grid 中添加独立的圆角衬底。衬底不参与内容测量，也不接管输入。
/// 调用方在引擎线程使用，布局和指针回调来自 UI 线程。
class ElementBackdrop final : private base::core::NonMovable
{
  public:
    using HoverCallback = std::function<void(bool)>;
    using FailureCallback = std::function<void(HRESULT)>;
    ElementBackdrop() = default;
    ~ElementBackdrop() noexcept;

    /// 可指定包含 source 的 Grid 直接子元素作为插入位置，指针事件仍绑定到 source。
    HRESULT Bind(const ElementNode& source, RuleEngine::BoundsCallback bounds, HoverCallback hover = {},
                 FailureCallback failure = {}, const ElementNode* container = nullptr) noexcept;
    /// Margin 的左上分量是相对 XAML 根的 DIP 坐标。允许只更新变动的属性。
    HRESULT Update(std::span<const PropertyAction> actions, TransitionSpec transition) noexcept;
    void Remove(TransitionSpec transition = {}) noexcept;

  private:
    struct Impl;
    std::shared_ptr<Impl> m_impl;
};
} // namespace gp::engine::xaml
