#include <gp/engine/runtime/startup_timing.h>

#include "gate.h"
#include "loader.h"
#include "services_setup.h"

#include <atomic>

namespace gp::apps::loader
{
namespace
{
// 运行时允许重启，加载器在同一进程只接收一次启动。TAP 类工厂可同步重入，不能等待。
constinit std::atomic_flag g_started{};
constinit std::atomic<bool> g_resident{false};
constinit std::atomic<bool> g_closing{false};

void Start(LoadPath path, const std::shared_ptr<engine::xaml::ExternalConnection>& connection = {})
{
    if (g_started.test() || g_closing.load())
    {
        return;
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
    options.registerServices = [connection](auto& services, auto& thread) {
        RegisterEngineServices(services, thread, connection);
    };
    if (g_started.test_and_set() || g_closing.load())
    {
        return;
    }

    // 在投递异步工作之前固定本 DLL。即使 COM 释放最后一个对象，后台回调也必须有有效代码。
    HMODULE pinned = nullptr;
    if (!::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                              reinterpret_cast<PCWSTR>(&g_module), &pinned))
    {
        g_started.clear();
        ::OutputDebugStringA("[loader] module pin failed\n");
        return;
    }
    g_resident.store(true);
    engine::runtime::MarkStartup(engine::runtime::StartupEvent::DllMain, g_dllEntry.QuadPart);
    if (FAILED(engine::runtime::Runtime::Instance().Initialize(options)))
    {
        g_started.clear();
        ::OutputDebugStringA("[loader] runtime start failed\n");
    }
    else if (g_closing.load())
    {
        // CLOSE 可能到达于通过闸门之后、Runtime 接收会话之前。
        Shutdown();
    }
}
} // namespace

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
