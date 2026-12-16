#include <gp/features/taskbar_transparency/factory.h>

#include "services_setup.h"

namespace gp::apps::loader
{
std::span<const engine::runtime::FeatureRegistration> GetFeatureRegistrations() noexcept
{
    static constexpr engine::runtime::FeatureRegistration kRegistrations[] = {
        {"taskbar_transparency", &features::taskbar_transparency::CreateTaskbarTransparencyFeature},
    };
    return kRegistrations;
}
} // namespace gp::apps::loader
