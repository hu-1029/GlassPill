#include <gp/base/core/scope.h>
#include <gp/base/os/os_info.h>
#include <gp/services/activity/activity.h>
#include <gp/services/displays/displays.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace
{
using namespace gp::contracts::ipc;
using namespace gp::services::activity;
constexpr UINT kRefresh = WM_APP + 51;

// 仅在隔离机上由测试程序持有重绘源。系统请求的 WM_PAINT 不计入自主提交。
struct Source
{
    HWND window = nullptr;
    DisplayTarget target{};
    ActivityGate gate;
    uint32_t running = Redrawing;
    uint32_t submissions = 0;
    uint32_t reasons = 0;
    uint64_t last = 0;
    ~Source()
    {
        if (window)
            DestroyWindow(window);
    }
};

struct Lab
{
    Monitor monitor;
    DisplayEpoch epoch{};
    Source sources[2]{};
    HRESULT error = S_OK;
    uint64_t start = 0;

    HRESULT Apply(UINT message) noexcept
    {
        for (uint32_t i = 0; i < 2; ++i)
        {
            auto& src = sources[i];
            auto state = monitor.Policy().Read(epoch, src.target.source);
            if (!state)
                return state.Error();
            const auto& value = state.Value();
            auto plan = src.gate.Plan(value, src.target, epoch, src.running);
            if (!plan)
                return plan.Error();
            const auto& delta = plan.Value();
            src.running = (src.running & ~delta.pause) | delta.resume;
            const auto status = src.gate.Confirm(value.sequence, delta.pause | delta.resume);
            if (FAILED(status))
                return status;
            src.reasons = value.reasons;
            std::printf(
                "[activity] ms=%llu event=%u seq=%llu source=%u reasons=%u running=%u submissions=%u lastMs=%llu\n",
                GetTickCount64() - start, message, static_cast<unsigned long long>(value.sequence), i, src.reasons,
                src.running, src.submissions, static_cast<unsigned long long>(src.last));
        }
        std::fflush(stdout);
        return S_OK;
    }
};

LRESULT CALLBACK Receive(HWND window, UINT message, WPARAM wParam, LPARAM lParam) noexcept
{
    auto* lab = reinterpret_cast<Lab*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (lab && SUCCEEDED(lab->error))
    {
        const auto status = lab->monitor.Handle(message, wParam, lParam);
        if (status == S_OK)
            lab->error = lab->Apply(message);
        else if (FAILED(status))
            lab->error = status;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

TEST(ActivityNative, IsolatedDualScreen)
{
    wchar_t flag[2]{};
    if (GetEnvironmentVariableW(L"GP_ACTIVITY_ISOLATED_WIN11", flag, 2) != 1 || flag[0] != L'1')
        GTEST_SKIP() << "Requires an isolated interactive dual-screen Windows 11 session";
    const auto os = gp::base::os::QueryOsInfo();
    ASSERT_TRUE(os);
    ASSERT_GE(os.Value().build, 22621U);
    ASSERT_FALSE(os.Value().isServer);
    ASSERT_TRUE(
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) ||
        AreDpiAwarenessContextsEqual(GetThreadDpiAwarenessContext(), DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2));
    const auto name = L"Local\\GlassPill.Test.Activity." + std::to_wstring(GetCurrentProcessId());
    gp::services::displays::Publisher publisher;
    ASSERT_EQ(publisher.Start(GetCurrentProcessId(), nullptr, name), S_OK);
    auto section = DisplaySection::OpenExisting(name, kDisplayMagic, kDisplayVersion);
    ASSERT_TRUE(section);
    DisplaySnapshot displays{};
    for (int i = 0; i < 500; ++i)
    {
        if (section.Value().Get()->TryRead(displays) && displays.status != E_PENDING)
            break;
        Sleep(10);
    }
    ASSERT_EQ(ValidateDisplays(displays), S_OK);
    Lab lab;
    lab.epoch = displays.epoch;
    const auto& first = displays.targets[0];
    const auto end = displays.targets.begin() + displays.count;
    const auto second = std::find_if(displays.targets.begin(), end,
                                     [&](const auto& t) { return std::wstring_view(t.source) != first.source; });
    ASSERT_NE(second, end);
    lab.sources[0].target = first;
    lab.sources[1].target = *second;
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = Receive;
    wc.hInstance = instance;
    wc.lpszClassName = L"GlassPill.Test.Activity";
    ASSERT_NE(RegisterClassW(&wc), 0);
    const auto unregister =
        gp::base::core::MakeScopeExit([&]() noexcept { UnregisterClassW(wc.lpszClassName, instance); });
    const auto receiver =
        CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    ASSERT_NE(receiver, nullptr);
    const auto cleanup = gp::base::core::MakeScopeExit([&]() noexcept {
        lab.monitor.Stop();
        DestroyWindow(receiver);
    });
    for (auto& src : lab.sources)
    {
        const auto& b = src.target.bounds;
        std::printf("[activity] build=%u.%u bounds=%d,%d,%d,%d\n", displays.build, displays.revision, b.left, b.top,
                    b.right, b.bottom);
        src.window =
            CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP | WS_VISIBLE | SS_GRAYRECT,
                            b.left + 16, b.top + 16, 16, 16, nullptr, nullptr, instance, nullptr);
        ASSERT_NE(src.window, nullptr);
    }
    lab.start = GetTickCount64();
    SetWindowLongPtrW(receiver, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&lab));
    ASSERT_EQ(lab.monitor.Start(receiver, kRefresh, displays), S_OK);
    ASSERT_EQ(lab.monitor.Subscriptions(), 8U);
    ASSERT_EQ(lab.Apply(0), S_OK);
    // 交互阶段切换真实前台或锁屏。第 45 至 80 秒叠加源 0 的手动暂停。
    uint64_t next = 0;
    bool manual = false;
    uint32_t baseline = 0;
    while (GetTickCount64() - lab.start < 120000)
    {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        ASSERT_EQ(lab.error, S_OK);
        const auto ms = GetTickCount64() - lab.start;
        if (manual != (ms >= 45000 && ms < 80000))
        {
            manual = !manual;
            ASSERT_EQ(lab.monitor.SetManual(first.source, manual), S_OK);
            ASSERT_EQ(lab.Apply(1), S_OK);
            if (manual)
                baseline = lab.sources[0].submissions;
            else
                EXPECT_EQ(lab.sources[0].submissions, baseline);
        }
        if (ms >= next)
        {
            for (auto& src : lab.sources)
            {
                if (!src.running)
                    continue;
                ASSERT_TRUE(RedrawWindow(src.window, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW));
                ++src.submissions;
                src.last = ms;
            }
            next = ms + 33;
        }
        const auto deadline = ms < 45000 ? 45000ULL : (ms < 80000 ? 80000ULL : 120000ULL);
        const auto wake =
            (lab.sources[0].running || lab.sources[1].running) ? (std::min<uint64_t>)(next, deadline) : deadline;
        if (wake > ms)
            ASSERT_NE(MsgWaitForMultipleObjectsEx(0, nullptr, static_cast<DWORD>(wake - ms), QS_ALLINPUT,
                                                  MWMO_INPUTAVAILABLE),
                      WAIT_FAILED);
    }
    for (const auto& src : lab.sources)
    {
        std::printf("[activity] final submissions=%u reasons=%u\n", src.submissions, src.reasons);
        EXPECT_GT(src.submissions, 0U);
    }
    EXPECT_GT(baseline, 0U);
    EXPECT_GT(lab.sources[0].submissions, baseline);
    lab.monitor.Stop();
    EXPECT_EQ(lab.monitor.Subscriptions(), 0U);
    EXPECT_FALSE(lab.monitor.Policy().Read(displays.epoch, first.source));
    EXPECT_EQ(lab.monitor.Handle(kRefresh, 0, 0), S_FALSE);
}
} // namespace
