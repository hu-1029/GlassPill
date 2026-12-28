#include "ui_dispatcher.h"

#include <gp/base/log/log.h>
#include <gp/engine/runtime/unload_scope.h>
#include <gp/engine/safety/guarded_call.h>

#include <wil/result.h>

#include <unordered_map>
#include <utility>
#include <vector>

namespace gp::engine::xaml::detail
{
struct UiDispatcher::Batch
{
    explicit Batch(DWORD id) : threadId(id) {}

    ~Batch() noexcept
    {
        // TryEnqueue 已接受但队列在执行前关闭时，只有委托释放能观测到丢弃。
        if (!tasks.empty())
        {
            GP_LOG_WARN("xaml", "Dispatcher dropped {} operations on thread {}", tasks.size(), threadId);
        }
    }

    DWORD threadId;
    std::vector<Task> tasks;
};

UiDispatcher::UiDispatcher(DWORD threadId, const void* identity, Post post)
    : m_threadId(threadId), m_identity(identity), m_post(std::move(post))
{
}

std::shared_ptr<UiDispatcher> UiDispatcher::Bind(DWORD threadId, const void* identity, Post post)
{
    static std::mutex mutex;
    static std::unordered_map<DWORD, std::weak_ptr<UiDispatcher>> queues;
    const std::lock_guard guard(mutex);
    if (auto current = queues[threadId].lock(); current && current->m_identity == identity)
    {
        return current;
    }
    std::erase_if(queues, [](const auto& pair) { return pair.second.expired(); });
    auto dispatcher = std::make_shared<UiDispatcher>(threadId, identity, std::move(post));
    queues[threadId] = dispatcher;
    return dispatcher;
}

HRESULT UiDispatcher::RunOn(DWORD threadId, Task task) noexcept
try
{
    runtime::UnloadScope::Track(task);
    RETURN_HR_IF(RPC_E_WRONG_THREAD, threadId != m_threadId);
    std::shared_ptr<Batch> batch;
    {
        const std::lock_guard guard(m_mutex);
        if (auto pending = m_pending.lock())
        {
            pending->tasks.push_back(std::move(task));
            return S_OK;
        }
        batch = std::make_shared<Batch>(threadId);
        batch->tasks.push_back(std::move(task));
        m_pending = batch;
    }

    // 请求由队列持有，队列关闭时即使回调不执行也能释放整批任务。
    const auto hr = safety::GuardedCall("xaml.enqueue", [&]() -> HRESULT {
        const bool accepted = m_post([self = shared_from_this(), batch, threadId]() noexcept {
            {
                const std::lock_guard guard(self->m_mutex);
                self->m_pending.reset();
            }
            // 截断本批后再运行，重入写入交给下一次投递。
            const auto tasks = std::exchange(batch->tasks, {});
            for (const auto& item : tasks)
            {
                const auto result = safety::GuardedCall("xaml.ui", item);
                if (FAILED(result))
                {
                    GP_LOG_WARN("xaml", "UI operation on thread {} skipped: 0x{:08X}", threadId,
                                static_cast<DWORD>(result));
                }
            }
        });
        return accepted ? S_OK : RO_E_CLOSED;
    });
    if (FAILED(hr))
    {
        {
            const std::lock_guard guard(m_mutex);
            m_pending.reset();
        }
        GP_LOG_WARN("xaml", "Dispatcher unavailable on thread {}, dropped {} operations: 0x{:08X}", threadId,
                    batch->tasks.size(), static_cast<DWORD>(hr));
        batch->tasks.clear();
    }
    return hr;
}
CATCH_RETURN()
} // namespace gp::engine::xaml::detail
