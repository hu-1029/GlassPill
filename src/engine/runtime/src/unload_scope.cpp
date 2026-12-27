#include <gp/engine/runtime/unload_scope.h>
#include <gp/engine/safety/guarded_call.h>

#include <atomic>
#include <utility>

namespace gp::engine::runtime
{
namespace
{
thread_local UnloadScope* g_current = nullptr;
}

struct UnloadScope::State
{
    explicit State(std::function<void(HRESULT)> callback) : completed(std::move(callback)) {}
    ~State() noexcept
    {
        (void)safety::GuardedCall("runtime.unload.complete", [&] { completed(result.load()); });
    }

    void Fail(HRESULT hr) noexcept
    {
        HRESULT expected = S_OK;
        if (FAILED(hr))
        {
            result.compare_exchange_strong(expected, hr);
        }
    }

    std::atomic<HRESULT> result{S_OK};
    std::function<void(HRESULT)> completed;
};

UnloadScope::UnloadScope(std::function<void(HRESULT)> completed, bool upgrade)
    : m_state(std::make_shared<State>(std::move(completed))), m_previous(std::exchange(g_current, this)),
      m_upgrade(upgrade)
{
}

UnloadScope::~UnloadScope() noexcept
{
    g_current = m_previous;
}

bool UnloadScope::Active() noexcept
{
    return g_current != nullptr;
}

bool UnloadScope::ForUpgrade() noexcept
{
    return g_current && g_current->m_upgrade;
}

void UnloadScope::Fail(HRESULT error) noexcept
{
    if (g_current)
    {
        g_current->m_state->Fail(error);
    }
}

void UnloadScope::Track(std::function<void()>& task) noexcept
{
    if (!g_current)
    {
        return;
    }
    // 即使队列接受后关闭、从未调用委托，最后一个副本也会报告丢弃。
    struct Pending
    {
        std::shared_ptr<State> state;
        ~Pending() noexcept
        {
            if (state)
            {
                state->Fail(RO_E_CLOSED);
            }
        }
    };
    const auto hr = safety::GuardedCall("runtime.unload.track", [&] {
        auto pending = std::make_shared<Pending>();
        std::function<void()> tracked = [pending, work = task] {
            auto state = std::exchange(pending->state, {});
            if (state)
            {
                state->Fail(safety::GuardedCall("runtime.unload.task", work));
            }
        };
        pending->state = g_current->m_state;
        task.swap(tracked);
    });
    Fail(hr);
}
} // namespace gp::engine::runtime
