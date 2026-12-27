#pragma once

#include <gp/engine/xaml/element_mirror.h>

#include <functional>
#include <memory>

namespace gp::engine::hook
{
class HookRegistry;
}

namespace gp::engine::runtime
{
class EngineThread;
}

namespace gp::engine::xaml
{
class ExternalConnection;
namespace detail
{
struct TreeState;
struct EarlyTreeTest;
} // namespace detail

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
    /// 在引擎 STA 立即尝试挂入。未就绪时通过模块加载和装配方提供的任务栏事件重试。
    /// subscribe 同步返回订阅令牌，事件须在同一 STA 分发。Detach 同时撤销等待。
    using SubscribeTaskbar = std::function<Subscription(std::function<void()>)>;
    /// 传入生命周期覆盖宿主的注册表时，优先在 XAML 宿主激活点挂入。默认走普通路径。
    HRESULT AttachWhenReady(const SubscribeTaskbar& subscribe, hook::HookRegistry* earlyHooks = nullptr) noexcept;
    /// 发布被动会话以承接外部通过 InitializeXamlDiagnosticsEx 注入的 TAP（不主动调用诊断初始化）。
    /// 已有连接时返回 S_FALSE。
    HRESULT AttachExternal(const std::shared_ptr<ExternalConnection>& connection = {}) noexcept;
    /// 等待 TAP 完成首次可视树回放（AdviseVisualTreeChange）并排空引擎线程上的初始变更队列。
    HRESULT WaitUntilReady(DWORD timeoutMs) const noexcept;
    /// 立即停用本次连接并清空镜像，后台撤销诊断订阅，不等待 UI 线程。
    void Detach() noexcept;
    [[nodiscard]] ElementMirror& Mirror() noexcept;
    /// 借用宿主所属的引擎线程，供订阅方投递延迟任务。
    [[nodiscard]] runtime::EngineThread& Engine() noexcept;
    /// 回调在引擎线程上执行。释放最后一个令牌即退订，失败返回空令牌。
    [[nodiscard]] Subscription Subscribe(Callback callback) noexcept;

  private:
    friend class RuleEngine;
    friend struct detail::EarlyTreeTest;
    detail::TreeState& State() noexcept;
    struct AttachRequest;
    static HRESULT Attach(const AttachRequest& request) noexcept;
    HRESULT Retry(bool expired = false) noexcept;
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace gp::engine::xaml
