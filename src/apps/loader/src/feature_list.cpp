#include "services_setup.h"

namespace gp::apps::loader
{
std::span<const engine::runtime::FeatureRegistration> GetFeatureRegistrations() noexcept
{
    // 全项目仅在此登记功能。B09 提供工厂后改为返回以下静态数组：
    // static constexpr engine::runtime::FeatureRegistration registrations[] = {
    //     {"taskbar_transparency", features::taskbar_transparency::CreateFeature},
    // };
    // return registrations;
    return {};
}
} // namespace gp::apps::loader
