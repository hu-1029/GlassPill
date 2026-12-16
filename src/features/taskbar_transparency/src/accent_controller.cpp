#include "accent_controller.h"

namespace gp::features::taskbar_transparency
{

HRESULT AccentController::Start(engine::runtime::FeatureContext& context) noexcept
{
    (void)context;
    m_started = true;
    return S_OK;
}

void AccentController::Stop() noexcept
{
    m_started = false;
}

void AccentController::OnSettingsChanged(const TransparencySettings& settings) noexcept
{
    (void)settings;
}

} // namespace gp::features::taskbar_transparency
