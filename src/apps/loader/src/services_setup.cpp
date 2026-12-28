#include "services_setup.h"

#include <gp/base/log/log.h>
#include <gp/base/os/os_info.h>
#include <gp/contracts/settings/general.h>
#include <gp/engine/hook/hook_registry.h>
#include <gp/engine/runtime/runtime.h>
#include <gp/engine/runtime/startup_timing.h>
#include <gp/engine/shell/shell_state.h>
#include <gp/engine/symbols/symbol_resolver.h>
#include <gp/engine/xaml/rule_engine.h>
#include <gp/engine/xaml/xaml_host.h>

#include <memory>
#include <utility>

namespace gp::apps::loader
{
engine::xaml::XamlHost::SubscribeTaskbar MakeTaskbarSubscription(
    HRESULT started, const std::shared_ptr<engine::shell::ShellStateSource>& source)
{
    if (FAILED(started))
    {
        return {};
    }
    return [source](std::function<void()> retry) {
        return source->Subscribe([retry = std::move(retry)](const auto&, const engine::shell::ShellStateDiff& diff) {
            if (diff.taskbarCreated)
            {
                retry();
            }
        });
    };
}

void RegisterEngineServices(engine::runtime::ServiceRegistry& services, engine::runtime::EngineThread& thread,
                            const std::shared_ptr<engine::xaml::ExternalConnection>& connection)
{
    using namespace engine;
    services.Register(std::make_shared<hook::HookRegistry>());
    services.Register(std::make_shared<symbols::SymbolResolver>(thread));

    auto source = std::make_shared<shell::ShellStateSource>();
    const HRESULT started =
        source->Start(thread, [] { runtime::Runtime::Instance().Shutdown(runtime::ShutdownReason::Normal); });
    if (SUCCEEDED(started))
    {
        services.Register(source);
    }
    else
    {
        // Current 仅在成功启动后可用。缺失服务由依赖它的功能自行降级。
        GP_LOG_WARN("loader", "shell state unavailable: 0x{:08X}", static_cast<DWORD>(started));
    }

    auto host = std::make_shared<xaml::XamlHost>(thread);
    services.Register(host);
    const auto os = base::os::QueryOsInfo();
    if (os)
    {
        // 规则引擎借用宿主的镜像，须先于挂入订阅变更，并在宿主之前销毁。
        services.Register(std::make_shared<xaml::RuleEngine>(*host, os.Value().build));
    }
    const auto* startup = services.Get<runtime::StartupContext>();
    const bool early = os && startup && startup->loadPath == runtime::LoadPath::ShellServiceObject &&
                       startup->config.Get(contracts::settings::general::kEarlyAttachMode) ==
                           contracts::settings::EarlyAttachMode::XamlHostHook;
    using runtime::StartupEvent;
    runtime::MarkStartup(!startup || startup->loadPath != runtime::LoadPath::ShellServiceObject ? StartupEvent::Injected
                         : early ? StartupEvent::XamlHostHook
                                 : StartupEvent::ShellServiceObject);
    const HRESULT hr = connection ? host->AttachExternal(connection)
                                  : host->AttachWhenReady(MakeTaskbarSubscription(started, source),
                                                          early ? services.Get<hook::HookRegistry>() : nullptr);
    if (FAILED(hr) && hr != E_NOT_VALID_STATE)
    {
        GP_LOG_WARN("loader", "XAML attach deferred: 0x{:08X}", static_cast<DWORD>(hr));
    }
}
} // namespace gp::apps::loader
