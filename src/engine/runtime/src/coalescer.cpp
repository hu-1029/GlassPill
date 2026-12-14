#include <gp/engine/runtime/coalescer.h>

#include <wil/result.h>

#include <mutex>
#include <utility>

namespace gp::engine::runtime
{
struct Coalescer::State
{
    std::mutex mutex;
    EngineThread::Task callback;
    // 定时任务独占窗口令牌的长期引用，线程停止丢弃任务时窗口也自然失效。
    std::weak_ptr<EngineThread::TimerId> pending;
};

Coalescer::Coalescer(EngineThread& engine, DWORD windowMs, EngineThread::Task callback)
    : m_engine(engine), m_windowMs(windowMs), m_state(std::make_shared<State>())
{
    m_state->callback = std::move(callback);
}

Coalescer::~Coalescer() noexcept
{
    Cancel();
}

HRESULT Coalescer::Trigger() noexcept
try
{
    const std::lock_guard lock(m_state->mutex);
    if (!m_state->callback)
    {
        return E_INVALIDARG;
    }
    if (!m_state->pending.expired())
    {
        return S_FALSE;
    }

    auto token = std::make_shared<EngineThread::TimerId>();
    *token = m_engine.PostDelayed(
        [weak = std::weak_ptr<State>(m_state), token] {
            const auto state = weak.lock();
            if (!state)
            {
                return;
            }
            {
                const std::lock_guard guard(state->mutex);
                if (state->pending.lock() != token)
                {
                    return;
                }
                // 回调中允许再次触发，且不能把旧窗口的取消请求带到新窗口。
                state->pending.reset();
            }
            state->callback();
        },
        m_windowMs);
    if (*token == EngineThread::kInvalidTimer)
    {
        return E_FAIL;
    }
    m_state->pending = token;
    return S_OK;
}
CATCH_RETURN()

void Coalescer::Cancel() noexcept
{
    std::shared_ptr<EngineThread::TimerId> token;
    {
        const std::lock_guard lock(m_state->mutex);
        token = m_state->pending.lock();
        m_state->pending.reset();
    }
    if (token)
    {
        (void)m_engine.Cancel(*token);
    }
}
} // namespace gp::engine::runtime
