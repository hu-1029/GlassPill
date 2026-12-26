#pragma once

#include <gp/engine/runtime/coalescer.h>

#include <memory>
#include <unordered_set>
#include <utility>

namespace gp::engine::shell::detail
{
struct PendingChanges
{
    std::unordered_set<HWND> windows;
    bool layout = false;
    int64_t zoomEventTicks = 0;
};

/// 仅在引擎线程访问。首个事件启动单次计时，同帧后续事件不再进入调度器。
class ShellFrame
{
  public:
    ShellFrame(runtime::EngineThread& engine, runtime::EngineThread::Task flush)
        : m_engine(engine), m_flush(std::move(flush)), m_timer(engine, 16, m_flush)
    {
    }

    HRESULT Queue(HWND hwnd, int64_t zoomEventTicks = 0) noexcept
    {
        if (hwnd)
        {
            try
            {
                if (!m_pending.windows.contains(hwnd))
                {
                    m_pending.windows.insert(hwnd);
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }
        else
        {
            m_pending.layout = true;
        }
        // 避免在 WinEvent 回调中执行订阅者。优先任务可提升已挂起的普通帧，仍只读一次最终状态。
        if (m_immediate)
        {
            return S_FALSE;
        }
        if (zoomEventTicks)
        {
            m_pending.zoomEventTicks = zoomEventTicks;
            try
            {
                auto ticket = std::make_shared<int>(0);
                if (SUCCEEDED(m_engine.Post([weak = std::weak_ptr<int>(ticket), flush = m_flush] {
                        if (!weak.expired())
                        {
                            flush();
                        }
                    })))
                {
                    m_immediate = std::move(ticket);
                    m_timer.Cancel();
                    return S_OK;
                }
            }
            catch (...)
            {
                // 投递失败时仍由原来的单次计时器兜底。
            }
        }
        if (m_scheduled)
        {
            return S_FALSE;
        }
        const HRESULT hr = m_timer.Trigger();
        m_scheduled = SUCCEEDED(hr);
        return hr;
    }

    PendingChanges Take()
    {
        m_immediate.reset();
        m_scheduled = false;
        return std::exchange(m_pending, {});
    }

    void Cancel() noexcept
    {
        m_immediate.reset();
        m_timer.Cancel();
        m_scheduled = false;
        m_pending = {};
    }

  private:
    runtime::EngineThread& m_engine;
    runtime::EngineThread::Task m_flush;
    std::shared_ptr<int> m_immediate;
    runtime::Coalescer m_timer;
    PendingChanges m_pending;
    bool m_scheduled = false;
};
} // namespace gp::engine::shell::detail
