#pragma once

#include <gp/contracts/ipc/activity.h>
#include <gp/contracts/settings/profile_capabilities.h>

namespace gp::services::activity
{
namespace ipc = gp::contracts::ipc;
enum class Capability : uint32_t
{
    Session,
    Foreground,
    Power,
    Presence,
    Animation,
    Notification,
    Count
};
struct Probe
{
    ipc::DisplayEpoch epoch;
    uint32_t build, revision, architecture;
    Capability capability;
    contracts::settings::ProbeOutcome outcome;
    HRESULT status;
    uint64_t sequence;
    bool notificationFullscreen;
};

struct Observation
{
    HRESULT session = E_PENDING, foreground = E_PENDING, power = E_PENDING;
    HRESULT presence = E_PENDING, animation = E_PENDING, notification = E_PENDING;
    bool locked = false, remote = false, suspended = false;
    bool idle = false, saver = false, lowBattery = false, reducedMotion = false;
    bool visible = false, notificationFullscreen = false;
    ipc::DisplayRect frame{};
};

// 同一线程串行操作。新拓扑先停止旧策略，旧任务及其恢复资格随所属源一并撤销。
class ActivityPolicy
{
  public:
    [[nodiscard]] HRESULT Start(const ipc::DisplaySnapshot& displays, const Observation& input) noexcept;
    [[nodiscard]] HRESULT Update(ipc::DisplayEpoch epoch, const Observation& input) noexcept;
    // 空源名表示全局暂停，和逐屏手动位相互独立。
    [[nodiscard]] HRESULT SetManual(ipc::DisplayEpoch epoch, std::wstring_view source, bool paused) noexcept;
    [[nodiscard]] gp::Result<ipc::ActivityState> Read(ipc::DisplayEpoch epoch, std::wstring_view source) const noexcept;
    [[nodiscard]] gp::Result<Probe> Inspect(ipc::DisplayEpoch epoch, Capability capability) const noexcept;
    void Stop() noexcept;

  private:
    ipc::DisplaySnapshot m_displays{};
    Observation m_input{};
    uint64_t m_sequence = 0;
    bool m_manual = false;
    std::array<bool, 32> m_local{};
};

// 借用当前消息线程的顶层窗口及其一个 WM_APP 消息号，调用者转交消息。每线程只允许一个事件源。
class Monitor
{
  public:
    Monitor() noexcept = default;
    ~Monitor() noexcept;
    Monitor(const Monitor&) = delete;
    Monitor& operator=(const Monitor&) = delete;
    [[nodiscard]] HRESULT Start(HWND receiver, UINT refresh, const ipc::DisplaySnapshot& displays) noexcept;
    // S_OK 表示已更新，调用者读取策略并向各资源所有者分发。S_FALSE 表示无关消息。
    [[nodiscard]] HRESULT Handle(UINT message, WPARAM wParam, LPARAM lParam) noexcept;
    [[nodiscard]] HRESULT SetManual(std::wstring_view source, bool paused) noexcept;
    [[nodiscard]] const ActivityPolicy& Policy() const noexcept
    {
        return m_policy;
    }
    [[nodiscard]] uint32_t Subscriptions() const noexcept;
    void Stop() noexcept;

  private:
    static void CALLBACK OnEvent(HWINEVENTHOOK hook, DWORD event, HWND window, LONG object, LONG child, DWORD,
                                 DWORD) noexcept;
    HWND m_receiver = nullptr;
    UINT m_refresh = 0;
    bool m_pending = false;
    bool m_started = false;
    bool m_session = false;
    bool m_modern = false;
    bool m_energySaver = false;
    std::array<HWINEVENTHOOK, 5> m_hooks{};
    HPOWERNOTIFY m_presence = nullptr, m_saver = nullptr;
    ipc::DisplayEpoch m_epoch{};
    Observation m_input{};
    ActivityPolicy m_policy;
};
} // namespace gp::services::activity
