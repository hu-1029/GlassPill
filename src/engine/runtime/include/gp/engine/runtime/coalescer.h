#pragma once

#include <gp/engine/runtime/engine_thread.h>

#include <memory>

namespace gp::engine::runtime
{
/// 从首次触发开始计时，后续触发合并到同一窗口，不延长截止时间。
/// engine 须比本对象活得更久。析构撤销待执行的回调，不等待已开始的回调。
class Coalescer final : private base::core::NonMovable
{
  public:
    Coalescer(EngineThread& engine, DWORD windowMs, EngineThread::Task callback);
    ~Coalescer() noexcept;

    /// 可并发调用。首次安排返回 S_OK，已合并返回 S_FALSE。
    HRESULT Trigger() noexcept;
    void Cancel() noexcept;

  private:
    struct State;
    EngineThread& m_engine;
    DWORD m_windowMs;
    std::shared_ptr<State> m_state;
};
} // namespace gp::engine::runtime
