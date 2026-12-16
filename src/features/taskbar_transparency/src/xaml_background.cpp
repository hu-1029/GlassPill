#include "xaml_background.h"

#include "rules/taskbar_rules.h"

namespace gp::features::taskbar_transparency
{

HRESULT XamlBackground::Start(engine::runtime::FeatureContext& context) noexcept
{
    const auto activeRules = rules::GetTaskbarRulesForBuild(context.Os().build);
    context.LogDebug("xaml background skeleton started (build={}, draft rules={})", context.Os().build,
                     activeRules.size());
    m_started = true;
    return S_OK;
}

void XamlBackground::Stop() noexcept
{
    m_started = false;
}

void XamlBackground::OnSettingsChanged(const TransparencySettings& settings) noexcept
{
    (void)settings;
}

} // namespace gp::features::taskbar_transparency
