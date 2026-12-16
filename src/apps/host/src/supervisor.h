#pragma once

#include "engine_supervisor.h"
#include "host_ipc.h"

#include <wil/resource.h>

namespace gp::apps::host
{
class HostEventLoop;
class TrayIcon;

/// 在宿主主线程上把系统事件接到状态机，所有等待对象的生命周期覆盖主循环。
class Supervisor : private base::core::NonMovable
{
  public:
    Supervisor(HostEventLoop& loop, TrayIcon& tray) noexcept;
    ~Supervisor() noexcept;

    [[nodiscard]] HRESULT Start() noexcept;
    void OnTaskbarCreated();

  private:
    void WatchExplorer();
    void UpdateWaitEntries();
    void OnExplorerExited();
    void ReadStatus();
    void ArmDeadline();
    void OnTimeout();

    HostEventLoop& m_loop;
    TrayIcon& m_tray;
    HostIpc m_ipc;
    EngineSupervisor m_engine;
    wil::unique_handle m_process;
};
} // namespace gp::apps::host
