#include "tree_session.h"

#include <gp/engine/safety/guarded_call.h>

#include <wil/result.h>

#include <algorithm>
#include <utility>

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

TreeSession::TreeSession(runtime::EngineThread& engine, std::shared_ptr<TreeState> tree)
    : m_engine(engine), m_tree(std::move(tree))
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
    return S_OK;
}

std::shared_ptr<Site> TreeSession::GetSite() const noexcept
{
    const std::lock_guard guard(m_tree->mutex);
    return m_site;
}

void TreeSession::MarkAdvised(HRESULT result) noexcept
{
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
        m_closed.store(true);
    }
    MarkAdvised(E_ABORT);
    m_closed.notify_all();
}

HRESULT TreeSession::Post(TreeChange::Kind kind, ElementNode node, std::optional<uint32_t> index) noexcept
try
{
    // 与 Close 串行，保证宿主退出后即使诊断端仍持有 TAP，也不会访问失效的引擎线程。
    const std::lock_guard guard(m_tree->mutex);
    if (Closed())
    {
        return S_FALSE;
    }
    return m_engine.Post([weak = weak_from_this(), kind, node = std::move(node), index]() mutable {
        if (const auto self = weak.lock())
        {
            self->Apply(kind, std::move(node), index);
        }
    });
}
CATCH_RETURN()

void TreeSession::Apply(TreeChange::Kind kind, ElementNode node, std::optional<uint32_t> index)
{
    std::vector<ElementHandle> changed;
    std::vector<std::weak_ptr<XamlHost::Callback>> listeners;
    {
        const std::lock_guard guard(m_tree->mutex);
        if (Closed())
        {
            return;
        }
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
    }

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
