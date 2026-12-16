#pragma once

// 宿主零轮询事件循环：基于 MsgWaitForMultipleObjectsEx 同时等待窗口消息与内核对象句柄。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>

#include <functional>
#include <vector>

namespace gp::apps::host
{

/// 需要加入主循环等待的内核对象句柄及其唤醒回调（为 B08-S4 监护 explorer 与引擎状态事件预留）。
struct WaitEntry
{
    HANDLE handle = nullptr;
    std::function<void()> onSignaled;
};

/// 宿主主线程事件循环：仅在消息到达或内核对象有信号时唤醒，不使用任何定时轮询。
class HostEventLoop : private gp::base::core::NonCopyable
{
  public:
    HostEventLoop() noexcept = default;
    ~HostEventLoop() noexcept = default;

    /// 替换当前等待的内核对象列表（最多 MAXIMUM_WAIT_OBJECTS - 1 个有效句柄）。
    void SetWaitEntries(std::vector<WaitEntry> entries);

    /// 请求退出主循环（投递 WM_QUIT）。
    void RequestQuit(int exitCode = 0) noexcept;

    /// 进入消息与内核对象混合等待循环，直至收到 WM_QUIT 后返回退出码。
    [[nodiscard]] int Run() noexcept;

  private:
    std::vector<WaitEntry> m_entries;
};

} // namespace gp::apps::host
