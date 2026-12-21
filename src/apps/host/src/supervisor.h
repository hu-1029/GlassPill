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
    void OnTaskbarCreated(bool broadcast = false);

  private:
    void WatchExplorer();
    void WatchTrayShow() noexcept;
    void WatchTaskbarBridge(DWORD pid) noexcept;
    void CheckTaskbarBridge();
    void StopWatchingTray() noexcept;
    void UpdateWaitEntries();
    void OnExplorerExited();
    // 仅在取得一致且尚无当前 PID 发布记录的快照时返回 true。
    bool ReadStatus();
    void ArmDeadline();
    void OnTimeout();
    void ScanConflicts(DWORD explorerPid) noexcept;

    HostEventLoop& m_loop;
    TrayIcon& m_tray;
    HostIpc m_ipc;
    EngineSupervisor m_engine;
    wil::unique_handle m_process;
    wil::unique_handle m_trayShown;
    wil::unique_hwineventhook m_showHook;
    wil::unique_hwineventhook m_bridgeHook;
    bool m_conflictScannedOnce = false;
    uint32_t m_publishedConflictFlags = contracts::ipc::kConflictNone;
    uint32_t m_notifiedConflictFlags = contracts::ipc::kConflictNone;
};
} // namespace gp::apps::host
