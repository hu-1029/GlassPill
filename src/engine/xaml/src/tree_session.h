#pragma once

#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/xaml/xaml_host.h>

#include <wil/resource.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace gp::engine::xaml::detail
{
class RuleStore;

struct TreeState
{
    ElementMirror mirror;
    std::mutex mutex;
    // RuleEngine 在同一把锁内登记、修改和撤销规则。工作线程不可持锁调用 XAML 属性方法。
    std::mutex rulesMutex;
    std::vector<RuleStore*> stores;
    std::vector<std::weak_ptr<XamlHost::Callback>> subscribers;
};

struct Site;

/// 每次 Attach 独享一个会话。旧 TAP 和队列中的旧任务只能访问原会话。
class TreeSession final : public std::enable_shared_from_this<TreeSession>
{
  public:
    TreeSession(runtime::EngineThread& engine, std::shared_ptr<TreeState> tree, bool early = false,
                bool deferReplay = false);
    HRESULT Bind(const std::shared_ptr<Site>& site) noexcept;
    void ListenerExited(HRESULT result) noexcept;
    void TrackListener() noexcept;
    [[nodiscard]] std::shared_ptr<Site> GetSite() const noexcept;
    HRESULT Post(TreeChange::Kind kind, ElementNode node, std::optional<uint32_t> index) noexcept;
    void MarkAdvised(HRESULT result) noexcept;
    HRESULT WaitForAdvised(DWORD timeoutMs) const noexcept;
    void Close() noexcept;
    [[nodiscard]] bool Closed() const noexcept
    {
        return m_closed.load();
    }
    [[nodiscard]] bool ForUpgrade() const noexcept
    {
        return Closed() && m_upgrade;
    }
    void WaitForClose() const noexcept
    {
        m_closed.wait(false);
    }

  private:
    void Apply(TreeChange::Kind kind, ElementNode node, std::optional<uint32_t> index);

    void Notify(TreeChange::Kind kind, const std::vector<ElementHandle>& changed,
                const std::vector<std::weak_ptr<XamlHost::Callback>>& listeners);

    runtime::EngineThread& m_engine;
    const bool m_early;
    bool m_deferReplay;
    std::vector<std::function<void()>> m_replay;
    std::shared_ptr<TreeState> m_tree;
    std::atomic<bool> m_closed{false};
    std::atomic<HRESULT> m_readyResult{E_PENDING};
    wil::unique_event m_readyEvent;
    std::shared_ptr<Site> m_site;
    bool m_listening = false;
    bool m_upgrade = false;
    HRESULT m_listenerResult = S_OK;
    std::function<void()> m_onExit;
};

/// 仅在创建 TAP 和内部解析对象时查找当前会话，系统回调不重新查找。
[[nodiscard]] std::shared_ptr<TreeSession> CurrentSession() noexcept;
HRESULT PublishSession(const std::shared_ptr<TreeSession>& session) noexcept;
} // namespace gp::engine::xaml::detail

namespace gp::engine::xaml
{
// 只配对一次，不在系统回调里等待 STA，也不让旧工厂查找后来启动的会话。
class ExternalConnection final
{
  public:
    using Ready = std::function<HRESULT(const std::shared_ptr<detail::TreeSession>&)>;
    HRESULT Publish(const std::shared_ptr<detail::TreeSession>& session);
    HRESULT Subscribe(Ready ready);

  private:
    std::mutex m_mutex;
    bool m_published = false;
    bool m_subscribed = false;
    std::weak_ptr<detail::TreeSession> m_session;
    Ready m_ready;
};
} // namespace gp::engine::xaml
