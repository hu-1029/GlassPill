#include <gp/base/os/module.h>
#include <gp/engine/runtime/startup_timing.h>

#include "gate.h"
#include "loader.h"
#include "services_setup.h"

#include <atomic>

namespace gp::apps::loader
{
namespace
{
// DLL 驻留与运行时是否仍在工作是两个独立状态。启动期间同步重入的 TAP 仍绑定当前会话。
enum class StartState
{
    Idle,
    Starting,
    Started
};
constinit std::atomic<StartState> g_state{StartState::Idle};
constinit std::atomic<bool> g_resident{false};
constinit std::atomic<bool> g_closing{false};

void Start(LoadPath path, const std::shared_ptr<engine::xaml::ExternalConnection>& connection = {})
{
    auto previous = g_state.load();
    if (g_closing.load() || previous == StartState::Starting)
    {
        return;
    }
    const bool reinstall = previous == StartState::Started;
    if (reinstall)
    {
        if (!connection || !CanStartFromInjection())
        {
            return;
        }
        // 卸载后原路径已不存在。不能让迟到的工厂请求重新激活已退役的映像。
        const auto file = base::os::GetModulePath(g_module);
        if (!file || ::GetFileAttributesW(file.Value().c_str()) == INVALID_FILE_ATTRIBUTES)
        {
            return;
        }
    }
    if (!ShouldActivate(path, nullptr))
    {
        if (path == LoadPath::ShellServiceObject)
        {
            engine::runtime::MarkStartup(engine::runtime::StartupEvent::SsoRejected);
        }
        return;
    }
    engine::runtime::RuntimeOptions options;
    options.module = g_module;
    options.loadPath = path;
    options.features = GetFeatureRegistrations();
    options.diagnosticDetails = DiagnosticDetails;
    options.registerServices = [connection](auto& services, auto& thread) {
        RegisterEngineServices(services, thread, connection);
    };
    if (g_closing.load() || !g_state.compare_exchange_strong(previous, StartState::Starting))
    {
        return;
    }

    // 在投递异步工作之前固定本 DLL。即使 COM 释放最后一个对象，后台回调也必须有有效代码。
    HMODULE pinned = nullptr;
    if (!g_resident.load() &&
        !::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                              reinterpret_cast<PCWSTR>(&g_module), &pinned))
    {
        g_state.store(previous);
        ::OutputDebugStringA("[loader] module pin failed\n");
        return;
    }
    g_resident.store(true);
    if (reinstall)
    {
        engine::runtime::BeginReinstallTiming();
    }
    else
    {
        engine::runtime::MarkStartup(engine::runtime::StartupEvent::DllMain, g_dllEntry.QuadPart);
    }
    const auto hr = engine::runtime::Runtime::Instance().Initialize(options);
    g_state.store(hr == S_OK ? StartState::Started : previous);
    if (FAILED(hr))
    {
        ::OutputDebugStringA("[loader] runtime start failed\n");
    }
    else if (g_closing.load())
    {
        // CLOSE 可能到达于通过闸门之后、Runtime 接收会话之前。
        Shutdown();
    }
}
} // namespace

bool CanStartFromInjection() noexcept
{
    const auto state = g_state.load();
    return !g_closing.load() &&
           (state == StartState::Idle ||
            (state == StartState::Started && engine::runtime::Runtime::Instance().CanRestartAfterUnload()));
}

void StartFromShellService()
{
    Start(LoadPath::ShellServiceObject);
}

void StartFromInjection(const std::shared_ptr<engine::xaml::ExternalConnection>& connection)
{
    Start(LoadPath::Injected, connection);
}

bool IsResident() noexcept
{
    return g_resident.load();
}

void Shutdown() noexcept
{
    g_closing.store(true);
    engine::runtime::Runtime::Instance().Shutdown(engine::runtime::ShutdownReason::Normal);
}
} // namespace gp::apps::loader
