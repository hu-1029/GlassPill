#include "gate.h"
#include "loader.h"

#include <atomic>

namespace gp::apps::loader
{
namespace
{
void Start(LoadPath path)
{
    // B07-S2 在此补齐功能清单和引擎服务。当前只传递加载来源和 DLL 句柄。
    engine::runtime::RuntimeOptions options;
    options.module = g_module;
    options.loadPath = path;
    if (FAILED(engine::runtime::Runtime::Instance().Initialize(options)))
    {
        ::OutputDebugStringA("[loader] runtime start failed\n");
    }
}
} // namespace

void StartFromShellService()
{
    if (ShouldActivate(LoadPath::ShellServiceObject, nullptr))
    {
        Start(LoadPath::ShellServiceObject);
    }
}

void StartFromInjection()
{
    // XAML 挂入可同步重入类工厂，不能在这里等待首次调用返回。
    static constinit std::atomic_flag started{};
    if (!started.test() && ShouldActivate(LoadPath::Injected, nullptr) && !started.test_and_set())
    {
        Start(LoadPath::Injected);
    }
}

void Shutdown() noexcept
{
    engine::runtime::Runtime::Instance().Shutdown(engine::runtime::ShutdownReason::Normal);
}
} // namespace gp::apps::loader
