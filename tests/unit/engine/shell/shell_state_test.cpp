#include <gp/base/core/scope.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/runtime/service_registry.h>
#include <gp/engine/shell/shell_state.h>

#include "shell_aggregator.h"
#include "shell_frame.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <semaphore>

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
