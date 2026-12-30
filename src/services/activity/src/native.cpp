#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/os/os_info.h>
#include <gp/services/activity/activity.h>

#include <algorithm>
#include <cstring>
#include <dwmapi.h>
#include <iterator>
#include <shellapi.h>
#include <utility>
#include <wtsapi32.h>

namespace gp::services::activity
{
namespace
{
using base::core::HResultFromLastError;
thread_local Monitor* current = nullptr;

// 使用公开的 GUID_ENERGY_SAVER_STATUS 值，兼容未声明该常量的 SDK。
constexpr GUID kEnergySaver{0x550e8400, 0xe29b, 0x41d4, {0xa7, 0x16, 0x44, 0x66, 0x55, 0x44, 0x00, 0x00}};

HRESULT Session(Observation& input) noexcept
{
    LPWSTR data = nullptr;
    DWORD bytes = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSSessionInfoEx, &data, &bytes))
        return HResultFromLastError();
    const auto release = base::core::MakeScopeExit([data]() noexcept { WTSFreeMemory(data); });
    if (!data || bytes < sizeof(WTSINFOEXW))
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    const auto& info = *reinterpret_cast<const WTSINFOEXW*>(data);
    if (info.Level != 1)
        return ipc::kDisplayUnsupported;
    const auto& state = info.Data.WTSInfoExLevel1;
    if (state.SessionFlags != WTS_SESSIONSTATE_LOCK && state.SessionFlags != WTS_SESSIONSTATE_UNLOCK)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    input.locked = state.SessionFlags == WTS_SESSIONSTATE_LOCK || state.SessionState != WTSActive;
    LPWSTR protocol = nullptr;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, WTS_CURRENT_SESSION, WTSClientProtocolType, &protocol,
                                     &bytes))
        return HResultFromLastError();
    const auto freeProtocol = base::core::MakeScopeExit([protocol]() noexcept { WTSFreeMemory(protocol); });
    if (!protocol || bytes != sizeof(USHORT))
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    input.remote = *reinterpret_cast<const USHORT*>(protocol) != 0 || GetSystemMetrics(SM_REMOTESESSION) != 0;
    return S_OK;
}

HRESULT Foreground(Observation& input) noexcept
{
    input.visible = false;
    input.frame = {};
    const auto window = GetForegroundWindow();
    if (!window || window == GetDesktopWindow() || window == GetShellWindow() || !IsWindowVisible(window) ||
        IsIconic(window))
        return S_OK;
    wchar_t name[64]{};
    if (!GetClassNameW(window, name, 64))
        return HResultFromLastError();
    if (std::wstring_view(name) == L"WorkerW" || std::wstring_view(name) == L"Progman")
        return S_OK;
    DWORD cloaked = 0;
    auto status = DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (FAILED(status) || cloaked)
        return status;
    // GetWindowRect 可能包含隐形缩放边框，不能据此将最大化窗口升级为全屏。
    RECT frame{};
    status = DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame));
    if (FAILED(status))
        return status;
    if (GetForegroundWindow() != window)
        return ipc::kDisplayStale;
    input.frame = {frame.left, frame.top, frame.right, frame.bottom};
    input.visible = true;
    return S_OK;
}

void RefreshWindow(Observation& input) noexcept
{
    input.foreground = Foreground(input);
    QUERY_USER_NOTIFICATION_STATE hint{};
    input.notification = SHQueryUserNotificationState(&hint);
    input.notificationFullscreen = hint == QUNS_RUNNING_D3D_FULL_SCREEN;
}

void RefreshSystem(Observation& input) noexcept
{
    SYSTEM_POWER_STATUS power{};
    input.power = GetSystemPowerStatus(&power) ? S_OK : HResultFromLastError();
    input.saver = power.SystemStatusFlag == 1;
    input.lowBattery = power.ACLineStatus == 0 && power.BatteryFlag != 255 && (power.BatteryFlag & 6U) != 0;
    BOOL enabled = TRUE;
    input.animation = SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) ? S_OK : HResultFromLastError();
    input.reducedMotion = !enabled;
}
} // namespace

Monitor::~Monitor() noexcept
{
    Stop();
}

HRESULT Monitor::Start(HWND receiver, UINT refresh, const ipc::DisplaySnapshot& displays) noexcept
{
    if (current || m_receiver)
        return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
    if (!receiver || GetWindowThreadProcessId(receiver, nullptr) != GetCurrentThreadId() || refresh < WM_APP ||
        refresh >= 0xC000)
        return E_INVALIDARG;
    const auto valid = ipc::ValidateDisplays(displays);
    if (FAILED(valid))
        return valid;
    const auto os = base::os::QueryOsInfo();
    if (!os)
        return os.Error();
    if (os.Value().isServer || os.Value().build < 22621)
        return ipc::kDisplayUnsupported;
    if (os.Value().build != displays.build || os.Value().ubr != displays.revision ||
        os.Value().nativeMachine != displays.architecture)
        return ipc::kDisplayStale;
    const auto rollback = base::core::MakeScopeExit([&]() noexcept {
        if (!m_started)
            Stop();
    });
    m_receiver = receiver;
    m_refresh = refresh;
    m_epoch = displays.epoch;
    m_modern = displays.build >= 26100;
    current = this;
    m_session = WTSRegisterSessionNotification(receiver, NOTIFY_FOR_THIS_SESSION) != FALSE;
    if (!m_session)
        return HResultFromLastError();
    m_presence = RegisterPowerSettingNotification(receiver, &GUID_SESSION_USER_PRESENCE, DEVICE_NOTIFY_WINDOW_HANDLE);
    if (!m_presence)
        return HResultFromLastError();
    m_saver = RegisterPowerSettingNotification(receiver, m_modern ? &kEnergySaver : &GUID_POWER_SAVING_STATUS,
                                               DEVICE_NOTIFY_WINDOW_HANDLE);
    if (!m_saver)
        return HResultFromLastError();
    constexpr DWORD events[][2] = {{EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND},
                                   {EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE},
                                   {EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE},
                                   {EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
                                   {EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED}};
    static_assert(std::size(events) == std::tuple_size_v<decltype(m_hooks)>);
    for (size_t i = 0; i < m_hooks.size(); ++i)
    {
        m_hooks[i] = SetWinEventHook(events[i][0], events[i][1], nullptr, OnEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
        if (!m_hooks[i])
            return HResultFromLastError();
    }
    m_input.session = Session(m_input);
    RefreshSystem(m_input);
    RefreshWindow(m_input);
    const auto status = m_policy.Start(displays, m_input);
    m_started = SUCCEEDED(status);
    return status;
}

void CALLBACK Monitor::OnEvent(HWINEVENTHOOK hook, DWORD event, HWND window, LONG object, LONG child, DWORD,
                               DWORD) noexcept
{
    auto* self = current;
    if (!self || self->m_pending || std::find(self->m_hooks.begin(), self->m_hooks.end(), hook) == self->m_hooks.end())
        return;
    if (event != EVENT_SYSTEM_FOREGROUND &&
        (object != OBJID_WINDOW || child != CHILDID_SELF || window != GetForegroundWindow()))
        return;
    // 仅排一次消息，不在可重入的系统回调中查询 Shell 或执行模块代码。
    self->m_pending = PostMessageW(self->m_receiver, self->m_refresh, 0, 0) != FALSE;
}

HRESULT Monitor::Handle(UINT message, WPARAM wParam, LPARAM lParam) noexcept
{
    if (current != this)
        return S_FALSE;
    if (message == m_refresh && m_pending)
    {
        m_pending = false;
        RefreshWindow(m_input);
    }
    else if (message == WM_WTSSESSION_CHANGE)
    {
        m_input.session = Session(m_input);
        if (wParam == WTS_SESSION_LOCK || wParam == WTS_CONSOLE_DISCONNECT || wParam == WTS_REMOTE_DISCONNECT)
            m_input.locked = true;
        RefreshWindow(m_input);
    }
    else if (message == WM_POWERBROADCAST && wParam == PBT_POWERSETTINGCHANGE)
    {
        const auto* setting = reinterpret_cast<const POWERBROADCAST_SETTING*>(lParam);
        if (!setting || setting->DataLength != sizeof(DWORD))
            return E_INVALIDARG;
        DWORD value = 0;
        std::memcpy(&value, setting->Data, sizeof(value));
        if (setting->PowerSetting == GUID_SESSION_USER_PRESENCE)
        {
            m_input.presence = value <= 2 ? S_OK : E_INVALIDARG;
            m_input.idle = value != 0;
        }
        else if (setting->PowerSetting == (m_modern ? kEnergySaver : GUID_POWER_SAVING_STATUS))
        {
            RefreshSystem(m_input);
            if (value > (m_modern ? 2U : 1U))
                m_input.power = E_INVALIDARG;
            m_energySaver = value != 0;
            m_input.saver = m_energySaver;
        }
        else
            return S_FALSE;
    }
    else if (message == WM_POWERBROADCAST && wParam == PBT_APMSUSPEND)
        m_input.suspended = true;
    else if (message == WM_POWERBROADCAST && (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND))
    {
        m_input.suspended = false;
        m_input.session = Session(m_input);
        RefreshWindow(m_input);
        RefreshSystem(m_input);
    }
    else if (message == WM_SETTINGCHANGE || (message == WM_POWERBROADCAST && wParam == PBT_APMPOWERSTATUSCHANGE))
        RefreshSystem(m_input);
    else
        return S_FALSE;
    m_input.saver = m_input.saver || m_energySaver;
    return m_started ? m_policy.Update(m_epoch, m_input) : S_FALSE;
}

HRESULT Monitor::SetManual(std::wstring_view source, bool paused) noexcept
{
    return m_policy.SetManual(m_epoch, source, paused);
}

uint32_t Monitor::Subscriptions() const noexcept
{
    uint32_t count = static_cast<uint32_t>(m_session);
    if (m_presence)
        ++count;
    if (m_saver)
        ++count;
    for (auto hook : m_hooks)
        if (hook)
            ++count;
    return count;
}

void Monitor::Stop() noexcept
{
    if (current == this)
        current = nullptr;
    for (auto& hook : m_hooks)
        if (hook)
            UnhookWinEvent(std::exchange(hook, nullptr));
    if (m_saver)
        UnregisterPowerSettingNotification(std::exchange(m_saver, nullptr));
    if (m_presence)
        UnregisterPowerSettingNotification(std::exchange(m_presence, nullptr));
    if (m_session)
        WTSUnRegisterSessionNotification(m_receiver);
    m_receiver = nullptr;
    m_started = false;
    m_session = false;
    m_pending = false;
    m_energySaver = false;
    m_input = {};
    m_policy.Stop();
}
} // namespace gp::services::activity
