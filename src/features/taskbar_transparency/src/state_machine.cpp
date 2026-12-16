#include "state_machine.h"

namespace gp::features::taskbar_transparency
{

void StateMachine::Start(const TransparencySettings& settings) noexcept
{
    m_settings = settings;
    m_started = true;
}

void StateMachine::Stop() noexcept
{
    m_settings = {};
    m_started = false;
}

void StateMachine::OnSettingsChanged(const TransparencySettings& settings) noexcept
{
    m_settings = settings;
}

} // namespace gp::features::taskbar_transparency
