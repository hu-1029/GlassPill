#include "tree_session.h"

#include <gp/engine/runtime/unload_scope.h>
#include <gp/engine/safety/guarded_call.h>
#include <gp/engine/xaml/tap_factory.h>

#include "rule_store.h"

#include <wil/result.h>

#include <algorithm>
#include <utility>

namespace gp::engine::xaml
{
std::shared_ptr<ExternalConnection> MakeExternalConnection()
{
    return std::make_shared<ExternalConnection>();
}

HRESULT ExternalConnection::Publish(const std::shared_ptr<detail::TreeSession>& session)
{
    Ready ready;
    {
        const std::lock_guard lock(m_mutex);
        if (std::exchange(m_published, true))
        {
            return E_UNEXPECTED;
        }
        m_session = session;
        ready = std::move(m_ready);
    }
    return ready ? ready(session) : S_OK;
}

HRESULT ExternalConnection::Subscribe(Ready ready)
{
    std::shared_ptr<detail::TreeSession> session;
    {
        const std::lock_guard lock(m_mutex);
        if (std::exchange(m_subscribed, true))
        {
            return S_FALSE;
        }
        if (!m_published)
        {
            m_ready = std::move(ready);
            return S_OK;
        }
        session = m_session.lock();
    }
    return session && !session->Closed() ? ready(session) : S_FALSE;
}
} // namespace gp::engine::xaml

namespace gp::engine::xaml::detail
{
namespace
{
std::mutex g_mutex;
std::weak_ptr<TreeSession> g_session;
} // namespace

std::shared_ptr<TreeSession> CurrentSession() noexcept
{
    const std::lock_guard guard(g_mutex);
    return g_session.lock();
}

HRESULT PublishSession(const std::shared_ptr<TreeSession>& session) noexcept
{
    const std::lock_guard guard(g_mutex);
    if (const auto current = g_session.lock(); current && !current->Closed())
    {
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }
    g_session = session;
    return S_OK;
}

TreeSession::TreeSession(runtime::EngineThread& engine, std::shared_ptr<TreeState> tree, bool early, bool deferReplay)
    : m_engine(engine), m_early(early), m_deferReplay(deferReplay), m_tree(std::move(tree))
{
    m_readyEvent.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
}

HRESULT TreeSession::Bind(const std::shared_ptr<Site>& site) noexcept
{
    const std::lock_guard guard(m_tree->mutex);
    if (Closed() || m_site)
    {
        return S_FALSE;
    }
    m_site = site;
    m_listening = true;
    return S_OK;
}

void TreeSession::TrackListener() noexcept
{
    if (!runtime::UnloadScope::Active())
    {
        return;
    }
    const std::lock_guard guard(m_tree->mutex);
    if (!m_listening)
    {
        runtime::UnloadScope::Fail(m_listenerResult);
        return;
    }
    // 与 ListenerExited 共用锁，仅显式卸载等待。不能在 STA 上同步等待 COM 回调。
    const auto hr = safety::GuardedCall("xaml.track_listener", [&] {
        m_onExit = [this] { THROW_IF_FAILED(m_listenerResult); };
        runtime::UnloadScope::Track(m_onExit);
    });
    runtime::UnloadScope::Fail(hr);
}

void TreeSession::ListenerExited(HRESULT result) noexcept
{
    std::function<void()> done;
    {
        const std::lock_guard guard(m_tree->mutex);
        m_listenerResult = result;
        m_listening = false;
        done = std::move(m_onExit);
    }
    if (done)
    {
        (void)safety::GuardedCall("xaml.listener_exit", done);
    }
}

std::shared_ptr<Site> TreeSession::GetSite() const noexcept
{
    const std::lock_guard guard(m_tree->mutex);
    return m_site;
}

void TreeSession::MarkAdvised(HRESULT result) noexcept
{
    std::vector<std::function<void()>> replay;
    {
        const std::lock_guard guard(m_tree->mutex);
        if (std::exchange(m_deferReplay, false))
        {
            replay.swap(m_replay);
            // 已运行的桌面可能有多个 XAML 根。等诊断端完成枚举再投递首批变更，
            // 避免回放中修改正在遍历的依赖对象。与后续增量共用同一把投递锁。
            if (SUCCEEDED(result) && !Closed() && !replay.empty())
            {
                result = safety::GuardedCall("xaml.replay", [&] {
                    return m_engine.Post([batch = std::move(replay)] {
                        for (const auto& apply : batch)
                        {
                            (void)safety::GuardedCall("xaml.replay.apply", apply);
                        }
                    });
                });
            }
        }
    }
    HRESULT expected = E_PENDING;
    m_readyResult.compare_exchange_strong(expected, result);
    if (m_readyEvent)
    {
        m_readyEvent.SetEvent();
    }
}

HRESULT TreeSession::WaitForAdvised(DWORD timeoutMs) const noexcept
{
    if (!m_readyEvent)
    {
        return E_HANDLE;
    }
    const DWORD waitResult = ::WaitForSingleObject(m_readyEvent.get(), timeoutMs);
    if (waitResult == WAIT_OBJECT_0)
    {
        return m_readyResult.load();
    }
    if (waitResult == WAIT_TIMEOUT)
    {
        return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
    }
    return HRESULT_FROM_WIN32(::GetLastError());
}

void TreeSession::Close() noexcept
{
    // 不在锁内释放 COM 引用，避免 Release 重入 SetSite。
    std::shared_ptr<Site> site;
    {
        const std::lock_guard guard(m_tree->mutex);
        if (Closed())
        {
            return;
        }
        site = std::move(m_site);
        m_tree->mirror.Clear();
        m_upgrade = runtime::UnloadScope::ForUpgrade();
        m_closed.store(true);
    }
    MarkAdvised(E_ABORT);
    m_closed.notify_all();
}

HRESULT TreeSession::Post(TreeChange::Kind kind, ElementNode node, std::optional<uint32_t> index) noexcept
try
{
    if (m_early)
    {
        if (Closed())
        {
            return S_FALSE;
        }
        Apply(kind, std::move(node), index);
        return S_OK;
    }
    // 与 Close 串行，保证宿主退出后即使诊断端仍持有 TAP，也不会访问失效的引擎线程。
    const std::lock_guard guard(m_tree->mutex);
    if (Closed())
    {
        return S_FALSE;
    }
    auto apply = [weak = weak_from_this(), kind, node = std::move(node), index]() mutable {
        if (const auto self = weak.lock())
        {
            self->Apply(kind, std::move(node), index);
        }
    };
    if (m_deferReplay)
    {
        m_replay.emplace_back(std::move(apply));
        return S_OK;
    }
    return m_engine.Post(std::move(apply));
}
CATCH_RETURN()

void TreeSession::Apply(TreeChange::Kind kind, ElementNode node, std::optional<uint32_t> index)
{
    InlineWrites writes;
    std::vector<ElementHandle> changed;
    std::vector<std::weak_ptr<XamlHost::Callback>> listeners;
    {
        const std::lock_guard guard(m_tree->mutex);
        if (Closed())
        {
            return;
        }
        const std::lock_guard ruleGuard(m_tree->rulesMutex);
        if (kind == TreeChange::Kind::Add)
        {
            const auto parent = node.parent;
            changed.push_back(node.handle);
            THROW_IF_FAILED(m_tree->mirror.OnAdd(parent, std::move(node), index));
        }
        else
        {
            THROW_IF_FAILED(m_tree->mirror.OnRemove(node.handle, &changed));
        }
        std::erase_if(m_tree->subscribers, [](const auto& entry) { return entry.expired(); });
        listeners = m_tree->subscribers;
        for (const auto handle : changed)
        {
            for (auto* store : m_tree->stores)
            {
                (void)safety::GuardedCall("xaml.rules",
                                          [&] { store->OnChange({kind, handle}, m_early ? &writes : nullptr); });
            }
        }
        if (m_early && !listeners.empty())
        {
            // 普通订阅者仍只在引擎 STA 运行，且不再二次更新镜像和规则。
            (void)m_engine.Post(
                [weak = weak_from_this(), kind, changed = std::move(changed), listeners = std::move(listeners)] {
                    if (const auto self = weak.lock())
                    {
                        self->Notify(kind, changed, listeners);
                    }
                });
        }
    }

    if (m_early)
    {
        for (const auto& write : writes)
        {
            if (Closed())
            {
                return;
            }
            (void)safety::GuardedCall("xaml.early.write", write);
        }
        return;
    }
    Notify(kind, changed, listeners);
}

void TreeSession::Notify(TreeChange::Kind kind, const std::vector<ElementHandle>& changed,
                         const std::vector<std::weak_ptr<XamlHost::Callback>>& listeners)
{
    // 允许订阅者在回调中退订或 Detach，且不能持锁调用外部代码。
    for (const auto handle : changed)
    {
        const TreeChange change{kind, handle};
        for (const auto& entry : listeners)
        {
            if (Closed())
            {
                return;
            }
            if (const auto callback = entry.lock())
            {
                (void)safety::GuardedCall("xaml.subscriber", [&] { (*callback)(change); });
            }
        }
    }
}
} // namespace gp::engine::xaml::detail
