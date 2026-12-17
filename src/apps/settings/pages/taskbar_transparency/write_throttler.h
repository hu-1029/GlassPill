#pragma once

// 连续拖动写入节流器：保证高频更新（如滑块/取色器拖动）最多每 interval（默认 50ms）提交一次，
// 并支持松开时立即 Flush 写入最终值或到期 Tick 刷盘。

#include <chrono>
#include <functional>

namespace gp::apps::settings
{

class WriteThrottler
{
  public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    explicit WriteThrottler(std::chrono::milliseconds interval = std::chrono::milliseconds(50),
                            std::function<void()> onFlush = {}) noexcept;

    /// 触发一次写请求：若距上次提交已超过 interval 则立即执行 onFlush 并返回 true；
    /// 否则合并为待提交状态并返回 false（需后续通过 Tick 或 Flush 提交最终值）。
    bool Trigger(TimePoint now);

    /// 使用当前单调时钟调用 Trigger。
    bool Trigger();

    /// 定时检查：若存在待提交更新且已到达节流窗口边界，则执行 onFlush 并返回 true。
    bool Tick(TimePoint now);

    /// 使用当前单调时钟调用 Tick。
    bool Tick();

    /// 立即刷新任何待提交更新（例如鼠标松开或页面离开时调用）；无待提交项时不做任何操作并返回 false。
    bool Flush(TimePoint now);

    /// 使用当前单调时钟调用 Flush。
    bool Flush();

    /// 是否存在尚未提交的合并更新。
    [[nodiscard]] bool HasPending() const noexcept
    {
        return m_pending;
    }

    /// 返回当前节流周期。
    [[nodiscard]] std::chrono::milliseconds Interval() const noexcept
    {
        return m_interval;
    }

    /// 仅取消待提交标记而不触发回调（用于恢复默认或外部刷新覆盖本地状态）。
    void CancelPending() noexcept
    {
        m_pending = false;
    }

    /// 重置节流器历史时间戳与待提交状态。
    void Reset() noexcept
    {
        m_hasCommitted = false;
        m_pending = false;
        m_lastCommit = {};
    }

  private:
    std::chrono::milliseconds m_interval;
    std::function<void()> m_onFlush;
    TimePoint m_lastCommit{};
    bool m_hasCommitted = false;
    bool m_pending = false;
};

} // namespace gp::apps::settings
