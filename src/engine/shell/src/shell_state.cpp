#include <gp/base/core/assert.h>
#include <gp/base/core/error.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/runtime/startup_timing.h>
#include <gp/engine/safety/guarded_call.h>
#include <gp/engine/shell/shell_state.h>
#include <gp/engine/shell/taskbar_locator.h>

#include "shell_aggregator.h"
#include "shell_frame.h"
#include "window_query.h"

#include <wil/result.h>

#include <algorithm>
#include <array>
#include <commctrl.h>
#include <dwmapi.h>
#include <iterator>
#include <string_view>
#include <utility>
#include <wtsapi32.h>

namespace gp::engine::shell
{
namespace
{
// 任务视图可能与引擎同进程，不能使用 WINEVENT_SKIPOWNPROCESS。
constexpr std::array<std::pair<DWORD, DWORD>, 5> kEventRanges{{
    {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND},
    {EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
    {EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE},
    {EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE},
    {EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED},
}};

bool OwnedHere(HWND hwnd) noexcept
{
    DWORD pid = 0;
    return hwnd && ::GetWindowThreadProcessId(hwnd, &pid) && pid == ::GetCurrentProcessId();
}

bool IsTaskbarCreation(HWND hwnd, HWND root) noexcept
{
    if (!OwnedHere(root))
    {
        return false;
    }
    wchar_t name[128]{};
    if (!::GetClassNameW(root, name, static_cast<int>(std::size(name))) ||
        (name != kPrimaryTaskbarClass && name != kSecondaryTaskbarClass))
    {
        return false;
    }
    if (root == hwnd)
    {
        return true;
    }
    return ::GetClassNameW(hwnd, name, static_cast<int>(std::size(name))) &&
           std::ranges::find(kXamlHostChildClasses, std::wstring_view(name)) != kXamlHostChildClasses.end();
}

detail::WindowSnapshot ReadWindow(HWND hwnd) noexcept
{
    detail::WindowSnapshot window;
    window.visible = ::IsWindowVisible(hwnd) != FALSE;
    window.child = ::GetAncestor(hwnd, GA_ROOT) != hwnd;
    window.minimized = ::IsIconic(hwnd) != FALSE;
    if (window.Excluded())
    {
        return window;
    }

    wchar_t buffer[256]{};
    const int length = ::GetClassNameW(hwnd, buffer, static_cast<int>(std::size(buffer)));
    if (length <= 0)
    {
        return {};
    }
    const std::wstring_view className(buffer, static_cast<size_t>(length));
    // 任务栏动画自身也会引发位置事件。桌面和任务栏不参与聚合，避免为它们同步查询 DWM。
    if (detail::IsShellWindow(className))
    {
        return {};
    }
    window.surface = detail::QuerySurface(hwnd, className);
    window.tool = (::GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0;
    // 先识别开始菜单等工具浮层，普通工具窗口始终没有贡献。
    if ((window.tool && !window.surface) || detail::IsWindowCloaked(hwnd))
    {
        return {};
    }
    window.monitor = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    window.zoomed = ::IsZoomed(hwnd) != FALSE;
    // 可见边界已经是物理坐标，不能再按窗口 DPI 缩放或把隐形拖动边框当作覆盖区域。
    if (FAILED(::DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &window.rect, sizeof(window.rect))))
        (void)::GetWindowRect(hwnd, &window.rect);
    return window;
}

BOOL CALLBACK CollectWindow(HWND hwnd, LPARAM context) noexcept
{
    try
    {
        auto& aggregate = *reinterpret_cast<detail::ShellAggregator*>(context);
        aggregate.Update(hwnd, ReadWindow(hwnd));
        return TRUE;
    }
    catch (...)
    {
        ::SetLastError(ERROR_OUTOFMEMORY);
        return FALSE;
    }
}
} // namespace

struct ShellStateSource::Impl : std::enable_shared_from_this<Impl>
{
    // OUTOFCONTEXT 回到注册线程。每个 STA 独立路由，无需进程级锁。
    static inline thread_local Impl* active = nullptr;
    runtime::EngineThread& engine;
    detail::ShellAggregator aggregate;
    detail::ShellFrame frame;
    std::array<HWINEVENTHOOK, kEventRanges.size()> hooks{};
    HWND receiver = nullptr;
    HWND desktop = nullptr;
    std::function<void()> onShellExit;
    bool taskbarCreated = false;
    bool observedTray = false;
    bool displayChanged = false;
    bool themeChanged = false;
    bool sessionNotifications = false;
    bool rescanWindows = false;
    std::vector<std::weak_ptr<Callback>> subscribers;

    explicit Impl(runtime::EngineThread& thread)
        : engine(thread), frame(thread, [this] { shared_from_this()->Flush(); })
    {
    }

    ~Impl() noexcept
    {
        Close();
    }

    void NotifyExit() noexcept
    {
        if (auto callback = std::exchange(onShellExit, {}))
        {
            (void)safety::GuardedCall("shell.exit", callback);
        }
    }

    void ObserveTray(HWND hwnd, runtime::StartupEvent event) noexcept
    {
        wchar_t name[64]{};
        if (!observedTray && OwnedHere(hwnd) && ::GetClassNameW(hwnd, name, static_cast<int>(std::size(name))) &&
            name == kPrimaryTaskbarClass && ::IsWindowVisible(hwnd) && !detail::IsWindowCloaked(hwnd))
        {
            observedTray = true;
            runtime::MarkStartup(event);
        }
    }

    static void CALLBACK OnEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG object, LONG child, DWORD, DWORD) noexcept
    {
        if (object != OBJID_WINDOW || child != CHILDID_SELF || !hwnd || !active || hwnd == active->receiver)
        {
            return;
        }
        if (event == EVENT_OBJECT_LOCATIONCHANGE)
        {
            LARGE_INTEGER ticks{};
            ::QueryPerformanceCounter(&ticks);
            if (::GetAncestor(hwnd, GA_ROOT) == hwnd)
            {
                const bool zoomed = ::IsZoomed(hwnd) != FALSE;
                const bool edge = zoomed != active->aggregate.WasMaximized(hwnd);
                if (!zoomed && !edge)
                {
                    RECT rect{};
                    wchar_t name[256];
                    const int length = ::GetClassNameW(hwnd, name, static_cast<int>(std::size(name)));
                    if (length > 0 && ::GetWindowRect(hwnd, &rect) &&
                        active->aggregate.CanIgnoreMove(hwnd, rect, {name, static_cast<size_t>(length)}))
                    {
                        // 保留此前已排队的帧。普通小窗移动本身无需启动计时器或同步访问 DWM。
                        return;
                    }
                }
                (void)active->frame.Queue(hwnd, edge ? ticks.QuadPart : 0);
            }
            return;
        }
        if (event == EVENT_OBJECT_DESTROY && hwnd == active->desktop)
        {
            // 单独销毁任务栏时引擎仍需工作。仅跟踪本进程拥有的 Shell 桌面。
            const auto shell = ::GetShellWindow();
            if (!OwnedHere(shell))
            {
                active->NotifyExit();
                return;
            }
            active->desktop = shell;
        }
        // 销毁时已无法可靠查询父窗口。未贡献过状态的子窗口也无需逐个排队。
        if (event == EVENT_OBJECT_DESTROY && !active->aggregate.HasContribution(hwnd))
        {
            return;
        }
        const auto root = event == EVENT_OBJECT_DESTROY ? hwnd : ::GetAncestor(hwnd, GA_ROOT);
        if (root == hwnd &&
            (event == EVENT_OBJECT_SHOW || event == EVENT_OBJECT_UNCLOAKED || event == EVENT_OBJECT_CREATE))
        {
            active->ObserveTray(hwnd, runtime::StartupEvent::TrayVisible);
        }
        if (event == EVENT_OBJECT_CREATE || event == EVENT_OBJECT_SHOW)
        {
            if (!active->desktop)
            {
                if (const auto shell = ::GetShellWindow(); OwnedHere(shell))
                {
                    active->desktop = shell;
                }
            }
            // 子窗口不参与最大化统计，但可能晚于父任务栏和 XAML 模块到达。
            if (IsTaskbarCreation(hwnd, root))
            {
                active->taskbarCreated = true;
                (void)active->frame.Queue(root);
                return;
            }
            if (event == EVENT_OBJECT_CREATE)
            {
                return;
            }
        }
        if (root != hwnd)
        {
            return;
        }
        (void)active->frame.Queue(hwnd);
    }

    static LRESULT CALLBACK OnMessage(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR,
                                      DWORD_PTR) noexcept
    {
        if (active && active->receiver == hwnd)
        {
            if (message == WM_ENDSESSION && wParam)
            {
                active->NotifyExit();
                return 0;
            }
            const bool resume =
                message == WM_POWERBROADCAST && (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND);
            const bool reconnect =
                message == WM_WTSSESSION_CHANGE && (wParam == WTS_SESSION_UNLOCK || wParam == WTS_CONSOLE_CONNECT ||
                                                    wParam == WTS_REMOTE_CONNECT || wParam == WTS_REMOTE_DISCONNECT);
            if (resume || reconnect || message == WM_DISPLAYCHANGE || message == WM_SETTINGCHANGE ||
                message == WM_DPICHANGED || message == WM_THEMECHANGED || message == WM_SYSCOLORCHANGE ||
                message == WM_DWMCOLORIZATIONCOLORCHANGED)
            {
                // 会话切换期间可能漏掉窗口事件，即使分辨率未变也需要重新枚举。
                active->rescanWindows |= resume || reconnect;
                active->displayChanged |=
                    resume || reconnect || message == WM_DISPLAYCHANGE || message == WM_DPICHANGED;
                active->themeChanged |=
                    message == WM_THEMECHANGED || message == WM_SYSCOLORCHANGE ||
                    message == WM_DWMCOLORIZATIONCOLORCHANGED ||
                    (message == WM_SETTINGCHANGE &&
                     (wParam == SPI_SETHIGHCONTRAST ||
                      (lParam && std::wstring_view(reinterpret_cast<LPCWSTR>(lParam)) == L"ImmersiveColorSet")));
                (void)active->frame.Queue(nullptr);
            }
            if (message == WM_CLOSE)
            {
                return 0;
            }
            if (message == WM_NCDESTROY)
            {
                active->receiver = nullptr;
            }
        }
        return ::DefSubclassProc(hwnd, message, wParam, lParam);
    }

    HRESULT Open()
    {
        if (active)
        {
            return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        }
        active = this;
        // HWND_MESSAGE 不接收广播。只在本 STA 创建一个永不显示的顶层消息接收窗口。
        receiver = ::CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, 0, 0, 0, 0, nullptr,
                                     nullptr, nullptr, nullptr);
        if (!receiver || !::SetWindowSubclass(receiver, OnMessage, 1, 0))
        {
            return base::core::HResultFromLastError();
        }
        // 终端服务可能尚未就绪。失败时继续接收电源、显示和主题广播。
        sessionNotifications = ::WTSRegisterSessionNotification(receiver, NOTIFY_FOR_THIS_SESSION) != FALSE;
        for (size_t i = 0; i < hooks.size(); ++i)
        {
            const auto [first, last] = kEventRanges[i];
            hooks[i] = ::SetWinEventHook(first, last, nullptr, OnEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
            if (!hooks[i])
            {
                return base::core::HResultFromLastError();
            }
        }
        // 订阅前就显示的任务栏只能给出时间上界，不能视为收到首次 SHOW。
        ObserveTray(::FindWindowW(kPrimaryTaskbarClass.data(), nullptr), runtime::StartupEvent::TrayAlreadyVisible);
        if (const auto shell = ::GetShellWindow(); OwnedHere(shell))
        {
            desktop = shell;
        }
        // 先挂钩再枚举，枚举过程中发生的变化留给下一帧校正。
        RETURN_IF_FAILED(RefreshLayout());
        (void)aggregate.Commit();
        return S_OK;
    }

    void Close() noexcept
    {
        if (active != this)
        {
            return;
        }
        active = nullptr;
        frame.Cancel();
        for (const auto hook : hooks)
        {
            if (hook)
            {
                ::UnhookWinEvent(hook);
            }
        }
        if (receiver)
        {
            if (sessionNotifications)
            {
                ::WTSUnRegisterSessionNotification(receiver);
            }
            ::RemoveWindowSubclass(receiver, OnMessage, 1);
            ::DestroyWindow(receiver);
            receiver = nullptr;
        }
        subscribers.clear();
    }

    HRESULT RefreshLayout(bool rescan = false)
    {
        auto monitors = EnumerateMonitors();
        if (monitors.empty())
        {
            return E_FAIL;
        }
        if (!rescan && aggregate.SameLayout(monitors))
        {
            return S_FALSE;
        }

        detail::ShellAggregator fresh;
        fresh.Reset(std::move(monitors));
        if (!::EnumWindows(CollectWindow, reinterpret_cast<LPARAM>(&fresh)))
        {
            return base::core::HResultFromLastError();
        }
        aggregate.ReplaceWindows(std::move(fresh));
        return S_OK;
    }

    void Flush()
    {
        const auto changes = frame.Take();
        const bool layoutChanged = changes.layout && RefreshLayout(std::exchange(rescanWindows, false)) == S_OK;
        if (!layoutChanged)
        {
            for (const HWND hwnd : changes.windows)
            {
                // 读帧末的实际状态，覆盖同帧 hide/show、销毁后句柄复用等情况。
                aggregate.Update(hwnd, ReadWindow(hwnd));
            }
        }
        auto diff = aggregate.Commit();
        diff.zoomEventTicks = changes.zoomEventTicks;
        diff.taskbarCreated = std::exchange(taskbarCreated, false);
        diff.displayChanged = std::exchange(displayChanged, false) || layoutChanged;
        diff.themeChanged = std::exchange(themeChanged, false);
        if (diff.taskbarCreated)
        {
            for (const auto hwnd : changes.windows)
            {
                if (IsTaskbarCreation(hwnd, hwnd))
                {
                    diff.taskbarMonitors.push_back(::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST));
                }
            }
        }
        if (diff.monitors.empty() && !diff.taskbarCreated && !diff.displayChanged && !diff.themeChanged)
        {
            return;
        }

        // 回调可退订、追加订阅或停止服务；本轮只访问起始时的订阅。
        std::erase_if(subscribers, [](const auto& entry) { return entry.expired(); });
        const auto listeners = subscribers;
        for (const auto& entry : listeners)
        {
            if (active != this)
            {
                break;
            }
            if (const auto callback = entry.lock())
            {
                (void)safety::GuardedCall("shell.subscriber", [&] { (*callback)(aggregate.Current(), diff); });
            }
        }
    }
};

ShellStateSource::~ShellStateSource() noexcept
{
    Stop();
}

HRESULT ShellStateSource::Start(runtime::EngineThread& engine, std::function<void()> onShellExit) noexcept
try
{
    RETURN_HR_IF(RPC_E_WRONG_THREAD, !engine.IsCurrentThread());
    if (m_impl)
    {
        return S_FALSE;
    }
    auto impl = std::make_shared<Impl>(engine);
    impl->onShellExit = std::move(onShellExit);
    RETURN_IF_FAILED(impl->Open());
    m_impl = std::move(impl);
    return S_OK;
}
CATCH_RETURN()

void ShellStateSource::Stop() noexcept
{
    if (m_impl)
    {
        GP_ASSERT(m_impl->engine.IsCurrentThread());
        m_impl->Close();
        m_impl.reset();
    }
}

const ShellState& ShellStateSource::Current() const noexcept
{
    GP_ASSERT(m_impl && m_impl->engine.IsCurrentThread());
    return m_impl->aggregate.Current();
}

ShellStateSource::Subscription ShellStateSource::Subscribe(Callback callback) noexcept
try
{
    if (!m_impl || !m_impl->engine.IsCurrentThread() || !callback)
    {
        return {};
    }
    auto listener = std::make_shared<Callback>(std::move(callback));
    auto& subscribers = m_impl->subscribers;
    std::erase_if(subscribers, [](const auto& entry) { return entry.expired(); });
    subscribers.emplace_back(listener);
    return listener;
}
catch (...)
{
    return {};
}
} // namespace gp::engine::shell
