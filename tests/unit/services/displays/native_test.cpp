#include <gp/base/os/os_info.h>
#include <gp/engine/shell/monitor.h>
#include <gp/services/displays/displays.h>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <string>
#include <thread>

namespace
{
using namespace gp::contracts::ipc;
using namespace std::chrono_literals;

TEST(DisplaysNative, IsolatedDesktopReadback)
{
    wchar_t flag[2]{};
    if (GetEnvironmentVariableW(L"GP_DISPLAYS_ISOLATED_WIN11", flag, 2) != 1 || flag[0] != L'1')
        GTEST_SKIP() << "Requires isolated Windows 11";
    const auto os = gp::base::os::QueryOsInfo();
    ASSERT_TRUE(os);
    ASSERT_GE(os.Value().build, 22621U);
    ASSERT_FALSE(os.Value().isServer);
    ASSERT_TRUE(
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) ||
        AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(), DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2));
    const auto name = L"Local\\GlassPill.Test.NativeDisplays." + std::to_wstring(GetCurrentProcessId());
    gp::services::displays::Publisher producer;
    ASSERT_EQ(producer.Start(GetCurrentProcessId(), nullptr, name), S_OK);
    auto section = DisplaySection::OpenExisting(name, kDisplayMagic, kDisplayVersion);
    ASSERT_TRUE(section);
    DisplaySnapshot s{};
    for (int i = 0; i < 500; ++i)
    {
        if (section.Value().Get()->TryRead(s) && s.status != E_PENDING)
            break;
        std::this_thread::sleep_for(10ms);
    }
    std::printf("build=%u.%u status=%08lX targets=%u\n", s.build, s.revision, static_cast<unsigned long>(s.status),
                s.count);
    ASSERT_EQ(ValidateDisplays(s), S_OK);
    ASSERT_EQ(s.build, os.Value().build);
    auto monitors = gp::engine::shell::EnumerateMonitors();
    ASSERT_FALSE(monitors.empty());
    for (uint32_t i = 0; i < s.count; ++i)
    {
        const auto& t = s.targets[i];
        const auto& b = t.bounds;
        auto* monitor =
            gp::engine::shell::FindMonitor(monitors, MonitorFromPoint({b.left, b.top}, MONITOR_DEFAULTTONULL));
        ASSERT_NE(monitor, nullptr);
        EXPECT_EQ(monitor->dpi, t.dpi);
        EXPECT_EQ(monitor->work.bottom, t.work.bottom);
        EXPECT_EQ(monitor->work.top, t.work.top);
        EXPECT_EQ(monitor->work.left, t.work.left);
        EXPECT_EQ(monitor->work.right, t.work.right);
        const DisplayPoint edge{t.work.right - 1, t.work.bottom - 1};
        EXPECT_EQ(ToPhysical(t, ToLogical(t, edge).Value()).Value(), edge);
        std::printf("build=%u.%u bounds=%d,%d,%d,%d work=%d,%d,%d,%d dpi=%u rotation=%u Hz=%u/%u identity=%08lX\n",
                    s.build, s.revision, b.left, b.top, b.right, b.bottom, t.work.left, t.work.top, t.work.right,
                    t.work.bottom, t.dpi, t.rotation, t.refreshNumerator, t.refreshDenominator,
                    static_cast<unsigned long>(t.identity));
    }
    producer.Stop();
    EXPECT_EQ(section.Value().Get()->Read().status, HRESULT_FROM_WIN32(ERROR_CANCELLED));
}
} // namespace
