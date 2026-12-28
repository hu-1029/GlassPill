#pragma once

#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/runtime/feature.h>
#include <gp/engine/runtime/service_registry.h>
#include <gp/engine/xaml/xaml_host.h>

#include <memory>
#include <span>

namespace gp::engine::shell
{
class ShellStateSource;
}

namespace gp::apps::loader
{
[[nodiscard]] engine::xaml::XamlHost::SubscribeTaskbar MakeTaskbarSubscription(
    HRESULT started, const std::shared_ptr<engine::shell::ShellStateSource>& source);
[[nodiscard]] std::span<const engine::runtime::FeatureRegistration> GetFeatureRegistrations() noexcept;
void RegisterEngineServices(engine::runtime::ServiceRegistry& services, engine::runtime::EngineThread& thread,
                            const std::shared_ptr<engine::xaml::ExternalConnection>& connection = {});
} // namespace gp::apps::loader
