#pragma once

#include <gp/base/core/win32.h>

#include <functional>
#include <memory>
#include <mutex>

namespace gp::engine::xaml::detail
{
// 每个 UI 队列独享一个调度器。旧元素保留旧队列，线程 ID 被复用也不会投向新任务栏。
class UiDispatcher final : public std::enable_shared_from_this<UiDispatcher>
{
  public:
    using Task = std::function<void()>;
    using Post = std::function<bool(Task)>;

    static std::shared_ptr<UiDispatcher> Bind(DWORD threadId, const void* identity, Post post);
    HRESULT RunOn(DWORD threadId, Task task) noexcept;

    UiDispatcher(DWORD threadId, const void* identity, Post post);

  private:
    struct Batch;
    const DWORD m_threadId;
    const void* const m_identity;
    const Post m_post;
    std::mutex m_mutex;
    std::weak_ptr<Batch> m_pending;
};
} // namespace gp::engine::xaml::detail
