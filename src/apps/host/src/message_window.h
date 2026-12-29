#pragma once

// 宿主窗口基础设施：同时维护 HWND_MESSAGE 命令窗口与隐藏顶层广播窗口（用于接收 TaskbarCreated 与主题切换）。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>

#include "cli.h"

#include <functional>

namespace gp::apps::host
{

/// 宿主窗口事件回调集合。
struct MessageWindowCallbacks
{
    std::function<void()> onTaskbarCreated;
    std::function<void(HostMessageCommand)> onHostCommand;
    std::function<void()> onThemeChanged;
    std::function<void(WPARAM, LPARAM)> onTrayCallback;
    std::function<void()> onSessionEnd;
    std::function<void()> onDiagnosticsReady;
    std::function<void()> onDisplaysChanged;
};

/// 宿主隐藏窗口组：
/// 1) HWND_MESSAGE 仅消息窗口（类名 kHostWindowClass），用于接收跨实例转发的 kHostCommandMessage；
/// 2) 隐藏顶层窗口（WS_POPUP | WS_EX_TOOLWINDOW），用于接收系统广播 TaskbarCreated、WM_SETTINGCHANGE 与托盘回调。
class MessageWindow : private gp::base::core::NonCopyable
{
  public:
    static constexpr UINT kDiagnosticsReady = WM_APP + 2U;
    /// 托盘图标回调消息号。
    static constexpr UINT kTrayCallbackMessage = WM_APP + 1U;

    MessageWindow() noexcept = default;
    ~MessageWindow() noexcept;

    /// 创建消息窗口与隐藏顶层广播窗口并绑定回调。
    /// 失败行为：窗口类注册或窗口创建失败返回对应 Win32 HRESULT；永不抛异常。
    [[nodiscard]] HRESULT Create(HINSTANCE instance, MessageWindowCallbacks callbacks) noexcept;

    /// 销毁窗口并注销窗口类；幂等、永不抛异常。
    void Destroy() noexcept;

    /// 返回 HWND_MESSAGE 命令窗口句柄。
    [[nodiscard]] HWND MessageHwnd() const noexcept
    {
        return m_messageHwnd;
    }

    /// 返回隐藏顶层窗口句柄（供 Shell_NotifyIcon 与右键菜单使用）。
    [[nodiscard]] HWND BroadcastHwnd() const noexcept
    {
        return m_broadcastHwnd;
    }

    /// 返回已注册的跨实例命令消息编号（kHostCommandMessage）。
    [[nodiscard]] UINT HostCommandMessageId() const noexcept
    {
        return m_hostCommandMessage;
    }

    /// 返回已注册的任务栏重建广播消息编号（kTaskbarCreatedMessage）。
    [[nodiscard]] UINT TaskbarCreatedMessageId() const noexcept
    {
        return m_taskbarCreatedMessage;
    }

    /// 查找当前用户会话内已运行宿主实例的命令消息窗口；不存在时返回 nullptr。
    [[nodiscard]] static HWND FindExisting() noexcept;

    /// 获取已注册的 kHostCommandMessage 消息编号（进程内安全重复调用）。
    [[nodiscard]] static UINT RegisterHostCommandMessage() noexcept;

  private:
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) noexcept;
    LRESULT HandleMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) noexcept;

    HINSTANCE m_instance = nullptr;
    HWND m_messageHwnd = nullptr;
    HWND m_broadcastHwnd = nullptr;
    UINT m_taskbarCreatedMessage = 0U;
    UINT m_hostCommandMessage = 0U;
    bool m_messageClassRegistered = false;
    bool m_broadcastClassRegistered = false;
    MessageWindowCallbacks m_callbacks;
};

} // namespace gp::apps::host
