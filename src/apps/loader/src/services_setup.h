#pragma once

#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/runtime/feature.h>
#include <gp/engine/runtime/service_registry.h>

#include <span>

namespace gp::apps::loader
{
[[nodiscard]] std::span<const engine::runtime::FeatureRegistration> GetFeatureRegistrations() noexcept;
void RegisterEngineServices(engine::runtime::ServiceRegistry& services, engine::runtime::EngineThread& thread);
} // namespace gp::apps::loader
