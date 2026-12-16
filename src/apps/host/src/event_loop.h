#pragma once

// 宿主零轮询事件循环：基于 MsgWaitForMultipleObjectsEx 同时等待窗口消息与内核对象句柄。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>

#include <functional>
#include <vector>

namespace gp::apps::host
{

/// 需要加入主循环等待的内核对象句柄及其唤醒回调。
struct WaitEntry
{
    HANDLE handle = nullptr;
    std::function<void()> onSignaled;
};

/// 宿主主线程事件循环：等待窗口消息、内核对象或一次性期限，不使用任何定时轮询。
class HostEventLoop : private gp::base::core::NonCopyable
{
  public:
    HostEventLoop() noexcept = default;
    ~HostEventLoop() noexcept = default;

    /// 替换当前等待的内核对象列表（最多 MAXIMUM_WAIT_OBJECTS - 1 个有效句柄）。
    void SetWaitEntries(std::vector<WaitEntry> entries);

    /// 使用 GetTickCount64 时间轴上的绝对期限，窗口消息和无关事件不会延长等待。空回调取消。
    void SetDeadline(ULONGLONG deadline, std::function<void()> callback);

    /// 请求退出主循环（投递 WM_QUIT）。
    void RequestQuit(int exitCode = 0) noexcept;

    /// 进入消息与内核对象混合等待循环，直至收到 WM_QUIT 后返回退出码。
    [[nodiscard]] int Run() noexcept;

  private:
    std::vector<WaitEntry> m_entries;
    ULONGLONG m_deadline = 0;
    std::function<void()> m_onTimeout;
};

} // namespace gp::apps::host
