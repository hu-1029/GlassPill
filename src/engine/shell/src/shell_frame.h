#pragma once

#include <gp/engine/runtime/coalescer.h>

#include <unordered_set>
#include <utility>

namespace gp::engine::shell::detail
{
struct PendingChanges
{
    std::unordered_set<HWND> windows;
    bool layout = false;
};

/// 仅在引擎线程访问。首个事件启动单次计时，同帧后续事件不再进入调度器。
class ShellFrame
{
  public:
    ShellFrame(runtime::EngineThread& engine, runtime::EngineThread::Task flush) : m_timer(engine, 16, std::move(flush))
    {
    }

    HRESULT Queue(HWND hwnd) noexcept
    {
        if (hwnd)
        {
            try
            {
                m_pending.windows.insert(hwnd);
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
        m_scheduled = false;
        return std::exchange(m_pending, {});
    }

    void Cancel() noexcept
    {
        m_timer.Cancel();
        m_scheduled = false;
        m_pending.windows.clear();
        m_pending.layout = false;
    }

  private:
    runtime::Coalescer m_timer;
    PendingChanges m_pending;
    bool m_scheduled = false;
};
} // namespace gp::engine::shell::detail
