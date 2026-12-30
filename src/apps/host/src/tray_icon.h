#pragma once

// 宿主系统托盘图标与右键菜单管理：NOTIFYICON_VERSION_4、固定 GUID、TaskbarCreated 恢复。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>

#include <wil/resource.h>

#include <functional>
#include <string>
#include <string_view>

namespace gp::apps::host
{

/// 托盘菜单动作回调集合。
struct TrayIconCallbacks
{
    std::function<void()> onBeforeMenu;
    std::function<bool()> hasUpdate;
    std::function<void()> onOpenSettings;
    std::function<void(bool paused)> onTogglePause;
    std::function<void()> onReload;
    std::function<void()> onExportDiagnostics;
    std::function<void()> onAbout;
    std::function<void()> onQuit;
};

/// 宿主托盘图标控制器。
class TrayIcon : private gp::base::core::NonCopyable
{
  public:
    TrayIcon() noexcept = default;
    ~TrayIcon() noexcept;

    /// 绑定托盘回调。同步添加图标由监护首次检查后触发。
    [[nodiscard]] HRESULT Create(HINSTANCE instance, HWND ownerHwnd, UINT callbackMessage,
                                 TrayIconCallbacks callbacks) noexcept;

    /// 移除托盘图标并释放图标句柄；幂等、永不抛异常。
    void Destroy() noexcept;

    /// 收到 TaskbarCreated 广播后标记旧图标失效，避免更新已失效的图标。
    void OnTaskbarCreated() noexcept;
    void FlushPendingIcon() noexcept;

    /// 保留当前状态的词条键，切换语言时无需重新查询引擎。
    void SetTooltipKey(std::string_view key) noexcept;
    void RefreshTooltip() noexcept;
    [[nodiscard]] std::string_view CurrentTooltipKey() const noexcept
    {
        // 暂停只替代正常运行提示，安全模式、故障和断连等信息优先。
        if (m_effectsPaused && m_tooltipKey == "host.tooltip.running")
            return "host.tooltip.paused";
        return m_tooltipKey;
    }

    /// 同步菜单勾选状态，不向引擎发送命令。
    void SetEffectsPaused(bool paused) noexcept;
    [[nodiscard]] bool IsEffectsPaused() const noexcept
    {
        return m_effectsPaused;
    }

    /// 通过同一托盘图标发送一次警告气泡。
    void ShowWarning(std::wstring_view title, std::wstring_view message) noexcept;

    /// 处理窗口收到的托盘回调消息（NOTIFYICON_VERSION_4 语义）。
    void HandleCallback(WPARAM wParam, LPARAM lParam) noexcept;

  private:
    [[nodiscard]] bool AddIcon() noexcept;
    void ShowContextMenu(POINT anchor) noexcept;

    HINSTANCE m_instance = nullptr;
    HWND m_hwnd = nullptr;
    UINT m_callbackMessage = 0U;
    bool m_added = false;
    bool m_addPending = false;
    bool m_useGuid = true;
    bool m_effectsPaused = false;
    std::string m_tooltipKey = "host.dialog.title";
    wil::unique_hicon m_icon;
    TrayIconCallbacks m_callbacks;
};

} // namespace gp::apps::host
