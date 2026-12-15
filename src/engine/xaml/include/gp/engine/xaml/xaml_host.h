#pragma once

#include <gp/engine/xaml/element_mirror.h>

#include <functional>
#include <memory>

namespace gp::engine::runtime
{
class EngineThread;
}

namespace gp::engine::xaml
{
struct TreeChange
{
    enum class Kind
    {
        Add,
        Remove
    };

    Kind kind;
    ElementHandle handle;
};

/// 由装配方注册到 ServiceRegistry，engine 必须覆盖本服务的生命周期。
class XamlHost final : private base::core::NonMovable
{
  public:
    using Callback = std::function<void(const TreeChange&)>;
    using Subscription = std::shared_ptr<const void>;

    explicit XamlHost(runtime::EngineThread& engine);
    ~XamlHost() noexcept;

    /// 串行调用 Attach 和 Detach。成功表示诊断连接已发起，订阅异步建立。
    /// XAML 尚未加载时返回 E_NOT_VALID_STATE，已有连接返回 S_FALSE。
    HRESULT Attach() noexcept;
    /// 立即停用本次连接并清空镜像，后台撤销诊断订阅，不等待 UI 线程。
    void Detach() noexcept;
    [[nodiscard]] ElementMirror& Mirror() noexcept;
    /// 回调在引擎线程上执行。释放最后一个令牌即退订，失败返回空令牌。
    [[nodiscard]] Subscription Subscribe(Callback callback) noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace gp::engine::xaml
