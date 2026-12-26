#include <gp/base/core/scope.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/runtime/service_registry.h>
#include <gp/engine/shell/shell_state.h>
#include <gp/engine/shell/taskbar_locator.h>

#include "shell_aggregator.h"
#include "shell_frame.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <semaphore>
#include <wtsapi32.h>

namespace
{
using gp::engine::runtime::EngineThread;
using gp::engine::runtime::ServiceRegistry;
using gp::engine::shell::MonitorShellState;
using gp::engine::shell::ShellState;
using gp::engine::shell::ShellStateDiff;
using gp::engine::shell::ShellStateSource;
using gp::engine::shell::detail::ShellAggregator;
using gp::engine::shell::detail::ShellFrame;
using gp::engine::shell::detail::WindowSnapshot;
using namespace std::chrono_literals;

TEST(ShellFrameTest, FiftyEventsProduceOneNotificationAndUnchangedFrameIsSilent)
{
    const auto monitor = reinterpret_cast<HMONITOR>(uintptr_t{1});
    const auto hwnd = reinterpret_cast<HWND>(uintptr_t{2});
    WindowSnapshot window{monitor, {}, true};
    window.zoomed = true;
    ShellAggregator model;
    model.Reset({{monitor}});
    (void)model.Commit();
    std::counting_semaphore<8> flushed{0};
    int notifications = 0;
    int frames = 0;
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    ShellFrame frame(engine, [&] {
        EXPECT_TRUE(engine.IsCurrentThread());
        const auto pending = frame.Take();
        EXPECT_EQ(1U, pending.windows.size());
        for (const auto handle : pending.windows)
        {
            model.Update(handle, window);
        }
        if (!model.Commit().monitors.empty())
        {
            ++notifications;
        }
        ++frames;
        flushed.release();
    });

    const auto burst = [&] {
        EXPECT_EQ(S_OK, frame.Queue(hwnd));
        for (int i = 1; i < 50; ++i)
        {
            EXPECT_EQ(S_FALSE, frame.Queue(hwnd));
        }
    };
    ASSERT_EQ(S_OK, engine.InvokeSync(burst, 5000));
    ASSERT_TRUE(flushed.try_acquire_for(5s));
    ASSERT_EQ(S_OK, engine.InvokeSync(burst, 5000));
    ASSERT_TRUE(flushed.try_acquire_for(5s));
    EXPECT_FALSE(flushed.try_acquire_for(60ms));
    ASSERT_EQ(S_OK, engine.Stop(5000));
    EXPECT_EQ(2, frames);
    EXPECT_EQ(1, notifications);
}

TEST(ShellFrameTest, ZoomPromotesPendingFrameAndCancelInvalidatesPostedWork)
{
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    std::counting_semaphore<> flushed{0};
    const auto hwnd = reinterpret_cast<HWND>(uintptr_t{2});
    ShellFrame frame(engine, [&] {
        const auto pending = frame.Take();
        EXPECT_TRUE(pending.layout);
        EXPECT_EQ(1U, pending.windows.size());
        EXPECT_EQ(123, pending.zoomEventTicks);
        flushed.release();
    });
    ASSERT_EQ(S_OK, engine.InvokeSync(
                        [&] {
                            EXPECT_EQ(S_OK, frame.Queue(hwnd, 1));
                            frame.Cancel();
                            EXPECT_EQ(S_OK, frame.Queue(nullptr));
                            EXPECT_EQ(S_OK, frame.Queue(hwnd, 123));
                            EXPECT_EQ(S_FALSE, frame.Queue(hwnd, 456));
                        },
                        5000));
    EXPECT_TRUE(flushed.try_acquire_for(5s));
    EXPECT_FALSE(flushed.try_acquire_for(60ms));
    EXPECT_EQ(S_OK, engine.Stop(5000));
}

TEST(ShellStateTest, ServiceRegistrationAndRestartOnEngineThread)
{
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    ASSERT_EQ(S_OK, engine.InvokeSync(
                        [&] {
                            ServiceRegistry services;
                            services.Register(std::make_shared<ShellStateSource>());
                            auto& source = services.Require<ShellStateSource>();
                            ASSERT_EQ(S_OK, source.Start(engine));
                            EXPECT_EQ(S_FALSE, source.Start(engine));
                            EXPECT_FALSE(source.Current().monitors.empty());
                            source.Stop();
                            source.Stop();
                            ASSERT_EQ(S_OK, source.Start(engine));
                            services.Clear();
                        },
                        5000));
    EXPECT_EQ(S_OK, engine.Stop(5000));
}

TEST(ShellStateTest, ForwardsDisplayAndThemeBroadcastsEvenWhenWindowStateIsUnchanged)
{
    EngineThread engine;
    ShellStateSource source;
    ShellStateSource::Subscription listener;
    std::counting_semaphore<> received{0};
    ASSERT_EQ(S_OK, engine.Start());
    const auto stop = gp::base::core::MakeScopeExit([&]() noexcept {
        (void)engine.InvokeSync([&] { source.Stop(); }, 5000);
        (void)engine.Stop(5000);
    });
    const auto setup = [&] {
        ASSERT_EQ(S_OK, source.Start(engine));
        listener = source.Subscribe([&](const ShellState&, const ShellStateDiff& diff) {
            if (diff.displayChanged && diff.themeChanged)
            {
                received.release();
            }
        });
        ASSERT_TRUE(listener);
        // 只向本测试 STA 的隐藏接收窗发送消息，避免影响桌面。
        ::EnumThreadWindows(
            ::GetCurrentThreadId(),
            [](HWND hwnd, LPARAM) noexcept -> BOOL {
                wchar_t name[32]{};
                if (::GetClassNameW(hwnd, name, 32) && ::lstrcmpiW(name, L"STATIC") == 0)
                {
                    ::SendMessageW(hwnd, WM_DISPLAYCHANGE, 32, MAKELPARAM(1920, 1080));
                    ::SendMessageW(hwnd, WM_THEMECHANGED, 0, 0);
                }
                return TRUE;
            },
            0);
    };
    ASSERT_EQ(S_OK, engine.InvokeSync(setup, 5000));
    EXPECT_TRUE(received.try_acquire_for(5s));
}

TEST(ShellStateTest, RefreshesAfterResumeUnlockRemoteSessionAndHighContrast)
{
    EngineThread engine;
    ShellStateSource source;
    ShellStateSource::Subscription listener;
    std::counting_semaphore<> display{0};
    std::counting_semaphore<> theme{0};
    ASSERT_EQ(S_OK, engine.Start());
    const auto stop = gp::base::core::MakeScopeExit([&]() noexcept {
        (void)engine.InvokeSync([&] { source.Stop(); }, 5000);
        (void)engine.Stop(5000);
    });
    HWND receiver = nullptr;
    ASSERT_EQ(S_OK, engine.InvokeSync(
                        [&] {
                            ASSERT_EQ(S_OK, source.Start(engine));
                            listener = source.Subscribe([&](const ShellState&, const ShellStateDiff& diff) {
                                if (diff.displayChanged)
                                {
                                    display.release();
                                }
                                if (diff.themeChanged)
                                {
                                    theme.release();
                                }
                            });
                            ::EnumThreadWindows(
                                ::GetCurrentThreadId(),
                                [](HWND hwnd, LPARAM target) noexcept -> BOOL {
                                    wchar_t name[32]{};
                                    if (::GetClassNameW(hwnd, name, 32) && ::lstrcmpiW(name, L"STATIC") == 0)
                                    {
                                        *reinterpret_cast<HWND*>(target) = hwnd;
                                        return FALSE;
                                    }
                                    return TRUE;
                                },
                                reinterpret_cast<LPARAM>(&receiver));
                        },
                        5000));
    ASSERT_NE(nullptr, receiver);
    ASSERT_TRUE(::PostMessageW(receiver, WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC, 0));
    EXPECT_TRUE(display.try_acquire_for(5s));
    for (const auto change : {WTS_SESSION_UNLOCK, WTS_REMOTE_CONNECT, WTS_REMOTE_DISCONNECT, WTS_CONSOLE_CONNECT})
    {
        ASSERT_TRUE(::PostMessageW(receiver, WM_WTSSESSION_CHANGE, change, 0));
        EXPECT_TRUE(display.try_acquire_for(5s));
    }
    ASSERT_EQ(S_OK,
              engine.InvokeSync([&] { ::SendMessageW(receiver, WM_SETTINGCHANGE, SPI_SETHIGHCONTRAST, 0); }, 5000));
    EXPECT_TRUE(theme.try_acquire_for(5s));
}

TEST(ShellStateTest, LateXamlChildNotifiesEvenWithoutMonitorChanges)
{
    using namespace gp::engine::shell;
    const auto module = ::GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.hInstance = module;
    wc.lpfnWndProc = ::DefWindowProcW;
    wc.lpszClassName = kSecondaryTaskbarClass.data();
    ASSERT_NE(0, ::RegisterClassW(&wc));
    const auto unregisterTray =
        gp::base::core::MakeScopeExit([&]() noexcept { ::UnregisterClassW(kSecondaryTaskbarClass.data(), module); });
    wc.lpszClassName = kXamlHostChildClasses.front().data();
    ASSERT_NE(0, ::RegisterClassW(&wc));
    const auto unregisterChild =
        gp::base::core::MakeScopeExit([&]() noexcept { ::UnregisterClassW(wc.lpszClassName, module); });
    const HWND tray = ::CreateWindowExW(0, kSecondaryTaskbarClass.data(), L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                        module, nullptr);
    ASSERT_NE(nullptr, tray);
    const auto destroy = gp::base::core::MakeScopeExit([&]() noexcept { ::DestroyWindow(tray); });
    EngineThread engine;
    ShellStateSource source;
    ShellStateSource::Subscription listener;
    std::counting_semaphore<> created{0};
    ASSERT_EQ(S_OK, engine.Start());
    const auto stop = gp::base::core::MakeScopeExit([&]() noexcept {
        (void)engine.InvokeSync([&] { source.Stop(); }, 5000);
        (void)engine.Stop(5000);
    });
    const auto setup = [&] {
        ASSERT_EQ(S_OK, source.Start(engine));
        listener = source.Subscribe([&](const ShellState&, const ShellStateDiff& diff) {
            if (diff.taskbarCreated)
            {
                EXPECT_TRUE(engine.IsCurrentThread());
                EXPECT_NE(std::ranges::find(diff.taskbarMonitors, ::MonitorFromWindow(tray, MONITOR_DEFAULTTONEAREST)),
                          diff.taskbarMonitors.end());
                created.release();
            }
        });
        ASSERT_TRUE(listener);
    };
    ASSERT_EQ(S_OK, engine.InvokeSync(setup, 5000));
    const HWND child =
        ::CreateWindowExW(0, wc.lpszClassName, L"", WS_CHILD, 0, 0, 0, 0, tray, nullptr, module, nullptr);
    ASSERT_NE(nullptr, child);
    ::NotifyWinEvent(EVENT_OBJECT_CREATE, child, OBJID_WINDOW, CHILDID_SELF);
    EXPECT_TRUE(created.try_acquire_for(5s));
}

TEST(ShellStateTest, DetectsRealMaximizeAndRestoreViaWinEvent)
{
    const HWND hwnd = ::CreateWindowExW(0, L"STATIC", L"GlassPillShellStateTest", WS_OVERLAPPEDWINDOW, 50, 50, 240, 160,
                                        nullptr, nullptr, ::GetModuleHandleW(nullptr), nullptr);
    ASSERT_NE(nullptr, hwnd);
    const auto destroy = gp::base::core::MakeScopeExit([hwnd]() noexcept { ::DestroyWindow(hwnd); });
    const auto monitor = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    std::counting_semaphore<8> changed{0};
    ShellStateSource source;
    ShellStateSource::Subscription listener;
    ShellStateSource::Subscription removed;
    int calls = 0;
    EngineThread engine;
    ASSERT_EQ(S_OK, engine.Start());
    const auto stop = gp::base::core::MakeScopeExit([&]() noexcept {
        (void)engine.InvokeSync([&] { source.Stop(); }, 5000);
        (void)engine.Stop(5000);
    });

    const auto setup = [&] {
        ASSERT_EQ(S_OK, source.Start(engine));
        const auto& initial = source.Current().monitors;
        const auto target = std::ranges::find(initial, monitor, &MonitorShellState::monitor);
        ASSERT_NE(initial.end(), target);
        ASSERT_FALSE(target->hasMaximizedWindow);
        listener = source.Subscribe([&](const ShellState& state, const ShellStateDiff& diff) {
            EXPECT_TRUE(engine.IsCurrentThread());
            EXPECT_EQ(&state, &source.Current());
            for (const auto& change : diff.monitors)
            {
                if (change.monitor == monitor && change.maximizedChanged)
                {
                    const auto it = std::ranges::find(state.monitors, monitor, &MonitorShellState::monitor);
                    ASSERT_NE(state.monitors.end(), it);
                    EXPECT_EQ(calls == 0, it->hasMaximizedWindow);
                    ++calls;
                    removed.reset();
                    changed.release();
                }
            }
        });
        ASSERT_TRUE(listener);
        removed = source.Subscribe([](const ShellState&, const ShellStateDiff& diff) {
            for (const auto& change : diff.monitors)
            {
                EXPECT_FALSE(change.maximizedChanged);
            }
        });
        ASSERT_TRUE(removed);
    };
    ASSERT_EQ(S_OK, engine.InvokeSync(setup, 5000));
    ASSERT_FALSE(HasFatalFailure());
    ::ShowWindow(hwnd, SW_MAXIMIZE);
    ASSERT_TRUE(::IsZoomed(hwnd));
    ASSERT_TRUE(changed.try_acquire_for(5s));
    ::ShowWindow(hwnd, SW_RESTORE);
    ASSERT_TRUE(changed.try_acquire_for(5s));
    ASSERT_EQ(S_OK, engine.InvokeSync([&] { source.Stop(); }, 5000));
    EXPECT_EQ(2, calls);
}
} // namespace
