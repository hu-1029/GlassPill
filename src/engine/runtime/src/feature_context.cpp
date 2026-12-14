#include <gp/engine/runtime/feature_context.h>

#include <format>
#include <string>
#include <utility>

namespace gp::engine::runtime
{
namespace
{

std::string MakeLogTag(std::string_view featureId)
{
    if (featureId.empty())
    {
        return "feature";
    }
    return std::format("feature.{}", featureId);
}

} // namespace

FeatureContext::FeatureContext(std::string_view featureId, const ServiceRegistry& services,
                               const base::config::ConfigStore& config, const base::os::OsInfo& osInfo,
                               StatusReporter statusReporter)
    : m_featureId(featureId), m_logTag(MakeLogTag(featureId)), m_services(services), m_config(&config),
      m_osInfo(osInfo), m_statusReporter(std::move(statusReporter))
{
}

void FeatureContext::ReportStatus(FeatureStatus status, HRESULT hr) noexcept
{
    if (!m_statusReporter)
    {
        return;
    }

    try
    {
        m_statusReporter(status, hr);
    }
    catch (...)
    {
    }
}

} // namespace gp::engine::runtime
