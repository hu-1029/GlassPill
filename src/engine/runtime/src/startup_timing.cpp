#include <gp/base/core/win32.h>
#include <gp/base/log/log.h>
#include <gp/engine/runtime/startup_timing.h>

#include <array>
#include <atomic>

namespace gp::engine::runtime
{
namespace
{
constexpr std::array kNames{"DllMain",
                            "SsoOpen",
                            "Initialize",
                            "Attach",
                            "HookAttach",
                            "BackgroundWrite",
                            "TrayVisible",
                            "TrayAlreadyVisible",
                            "ShellServiceObject",
                            "XamlHostHook",
                            "Injected",
                            "SsoFactory",
                            "SsoCreate",
                            "SsoExec",
                            "SsoRejected",
                            "SiteBound",
                            "AdviseBegin",
                            "AdviseEnd",
                            "FirstAdd",
                            "BackgroundRules",
                            "BackgroundMatch",
                            "DwmInstallBegin",
                            "DwmInstallEnd",
                            "TransparencyStart",
                            "TransparencySettingsReady",
                            "BackgroundStart",
                            "WindowScanBegin",
                            "WindowScanEnd",
                            "Reinstall"};
static_assert(kNames.size() == static_cast<size_t>(StartupEvent::Count));
struct Sample
{
    std::atomic<int64_t> ticks{};
    std::atomic_flag logged{};
};
constinit std::array<Sample, kNames.size()> g_samples{};

void Emit(size_t index) noexcept
{
    auto& sample = g_samples[index];
    const auto ticks = sample.ticks.load();
    const auto restart = g_samples[static_cast<size_t>(StartupEvent::Reinstall)].ticks.load();
    const auto run = restart ? restart : g_samples[static_cast<size_t>(StartupEvent::DllMain)].ticks.load();
    if (!ticks || !run || !base::log::ShouldLog(base::log::LogLevel::Info) || sample.logged.test_and_set())
    {
        return;
    }
    LARGE_INTEGER frequency{};
    ::QueryPerformanceFrequency(&frequency);
    GP_LOG_INFO("boot", "pid={} run={} event={} qpc={} hz={}", ::GetCurrentProcessId(), run, kNames[index], ticks,
                frequency.QuadPart);
}
} // namespace

void MarkStartup(StartupEvent event, int64_t ticks) noexcept
{
    const auto index = static_cast<size_t>(event);
    if (index >= g_samples.size() || g_samples[index].ticks.load())
    {
        return;
    }
    if (!ticks)
    {
        LARGE_INTEGER now{};
        ::QueryPerformanceCounter(&now);
        ticks = now.QuadPart;
    }
    int64_t empty = 0;
    if (g_samples[index].ticks.compare_exchange_strong(empty, ticks) && event != StartupEvent::HookAttach)
    {
        Emit(index);
    }
}

void BeginReinstallTiming() noexcept
{
    for (auto& sample : g_samples)
    {
        sample.ticks.store(0);
        sample.logged.clear();
    }
    MarkStartup(StartupEvent::Reinstall);
}

void FlushStartupTiming() noexcept
{
    for (size_t i = 0; i < g_samples.size(); ++i)
    {
        Emit(i);
    }
}
} // namespace gp::engine::runtime
