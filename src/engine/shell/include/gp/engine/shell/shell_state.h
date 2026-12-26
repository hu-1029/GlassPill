#pragma once

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace gp::engine::runtime
{
class EngineThread;
}

namespace gp::engine::shell
{
struct MonitorShellState
{
    HMONITOR monitor = nullptr;
    bool hasMaximizedWindow = false;
    bool startOpen = false;
    bool searchOpen = false;
    bool taskViewOpen = false;
    bool hasFullscreenWindow = false;

    bool operator==(const MonitorShellState&) const = default;
};

struct ShellState
{
    std::vector<MonitorShellState> monitors;
    uint64_t sequence = 0;
};

/// 新增、移除显示器时单独标记，五个字段以缺席时均为 false 计算差异。
struct MonitorShellDiff
{
    HMONITOR monitor = nullptr;
    bool added = false;
    bool removed = false;
    bool maximizedChanged = false;
    bool startChanged = false;
    bool searchChanged = false;
    bool taskViewChanged = false;
    bool fullscreenChanged = false;
};

struct ShellStateDiff
{
    std::vector<MonitorShellDiff> monitors;
    // 本进程任务栏或其 XAML 宿主创建、显示。即使显示器快照不变也会通知。
    bool taskbarCreated = false;
    // 外观变化可能不改变任何窗口状态，仍需通知订阅者。
    bool displayChanged = false;
    bool themeChanged = false;
    std::vector<HMONITOR> taskbarMonitors;
    // 本批首个最大化/还原位置事件进入 WinEvent 回调时的 QPC，零表示没有对应事件。
    int64_t zoomEventTicks = 0;
};

/// 由装配方注册到 ServiceRegistry。启动、使用、停止及运行中的析构均在引擎 STA 上进行。
class ShellStateSource final : private base::core::NonMovable
{
  public:
    using Callback = std::function<void(const ShellState&, const ShellStateDiff&)>;
    using Subscription = std::shared_ptr<const void>;

    ShellStateSource() = default;
    ~ShellStateSource() noexcept;

    /// 同一引擎线程只运行一个事件源。成功后可立即读取初始快照，重复启动返回 S_FALSE。
    /// 可选退出回调用于已确认的会话结束或本进程 Shell 桌面窗口销毁。
    HRESULT Start(runtime::EngineThread& engine, std::function<void()> onShellExit = {}) noexcept;
    void Stop() noexcept;

    /// 仅在运行中的引擎线程上借用，引用有效至下次变更或停止。
    [[nodiscard]] const ShellState& Current() const noexcept;
    /// 仅通知后续变化。释放最后一个令牌或停止服务即退订，失败返回空令牌。
    [[nodiscard]] Subscription Subscribe(Callback callback) noexcept;

  private:
    struct Impl;
    std::shared_ptr<Impl> m_impl;
};
} // namespace gp::engine::shell
