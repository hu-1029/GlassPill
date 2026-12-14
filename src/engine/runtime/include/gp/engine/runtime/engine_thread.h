#pragma once

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>

namespace gp::engine::runtime
{
/// 带消息窗口的专用 STA。可从任意线程投递，所有回调都在同一线程受保护地执行。
class EngineThread final : private base::core::NonMovable
{
  public:
    using Task = std::function<void()>;
    using TimerId = uint64_t;
    static constexpr TimerId kInvalidTimer = 0;

    EngineThread() = default;
    ~EngineThread() noexcept;

    /// 窗口就绪后返回。重复启动返回 S_FALSE，停止完成后可重新启动。
    HRESULT Start() noexcept;
    /// 成功入队返回 S_OK。停止期间及停止后拒绝新任务。
    HRESULT Post(Task task) noexcept;
    /// 单次延迟任务，失败返回 kInvalidTimer。Cancel 成功时保证回调不会执行。
    [[nodiscard]] TimerId PostDelayed(Task task, DWORD ms) noexcept;
    HRESULT Cancel(TimerId id) noexcept;

    /// 同线程直接执行。超时返回 HRESULT_FROM_WIN32(ERROR_TIMEOUT) 并跳过尚未开始的任务。
    /// 已开始的任务可能在返回后完成，捕获对象须保持有效。
    HRESULT InvokeSync(Task task, DWORD timeoutMs) noexcept;
    [[nodiscard]] bool IsCurrentThread() const noexcept;
    /// 借用的消息窗口，仅在运行期间有效，调用方不得销毁。
    [[nodiscard]] HWND MessageWindow() const noexcept;

    /// 撤销定时器并排空普通队列。在引擎线程上只请求退出，返回 S_FALSE。
    /// 超时丢弃剩余队列，不强杀执行中的任务。可再次 Stop 等待退出后再卸载模块。
    HRESULT Stop(DWORD timeoutMs) noexcept;

  private:
    friend class Runtime;
    // 让运行时在消息循环意外结束时仍能在原 STA 上撤销订阅和服务。
    HRESULT StartWithExitHandler(Task handler) noexcept;
    struct State;
    [[nodiscard]] std::shared_ptr<State> Current() const noexcept;

    mutable std::mutex m_mutex;
    std::shared_ptr<State> m_state;
};
} // namespace gp::engine::runtime
