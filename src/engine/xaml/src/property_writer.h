#pragma once

#include <gp/engine/xaml/rule_engine.h>

#include <atomic>
#include <inspectable.h>
#include <optional>

namespace gp::engine::xaml::detail
{
// 匹配期间仅收集操作，释放镜像和规则锁后在当前 UI 回调内执行，允许 SetValue 重入。
using InlineWrites = std::vector<std::function<void()>>;

/// 每个元素属性独享一个绑定，原始本地值只在所属 UI 线程捕获和使用。
class PropertyBinding : public std::enable_shared_from_this<PropertyBinding>
{
  public:
    virtual ~PropertyBinding() = default;
    HRESULT Write(const PropertyAction& action, TransitionSpec transition = {}, InlineWrites* writes = nullptr,
                  ElementRule::WriteObserver onWritten = nullptr) noexcept;
    void Restore(TransitionSpec transition = {}) noexcept;
    void Discard() noexcept
    {
        // 立刻使队列中的旧写入失效，仍需在原 UI 线程释放已保存的本地对象。
        m_removed.store(true);
        Restore();
    }

  protected:
    struct Original
    {
        bool unset;
        std::shared_ptr<void> local; // 保留原始对象身份，本地 null 也与未设置区分。
    };
    virtual HRESULT Run(std::function<void()> task) = 0;
    virtual Original ReadLocalValue() = 0;
    virtual void SetValue(const PropertyValue& value, TransitionSpec transition) = 0;
    virtual void SetLocalValue(const std::shared_ptr<void>& value, TransitionSpec transition) = 0;
    virtual void ClearValue(TransitionSpec transition) = 0;
    virtual void CancelAnimation() {}

  private:
    std::optional<Original> m_original;
    std::atomic<bool> m_removed{false};
};

struct IPropertyWriter
{
    virtual ~IPropertyWriter() = default;
    virtual std::shared_ptr<PropertyBinding> Open(const ElementNode& node, PropertyId property) = 0;
    /// 释放返回的令牌时撤销两个布局事件。
    virtual std::shared_ptr<void> Observe(const ElementNode& node, RuleEngine::BoundsCallback callback) = 0;
};

std::unique_ptr<IPropertyWriter> MakePropertyWriter();
void CaptureElementContext(ElementNode& node, IInspectable* target = nullptr) noexcept;
} // namespace gp::engine::xaml::detail
