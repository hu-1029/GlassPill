#include <gp/contracts/ids/ids.h>
#include <gp/contracts/settings/general.h>
#include <gp/engine/safety/safe_mode.h>

namespace gp::engine::safety
{
gp::Result<SafeModeInputs> ReadSafeModeInputs(const CrashGuard& guard, const base::config::ConfigStore& config,
                                              const base::os::OsInfo& os) noexcept
{
    const auto count = guard.FailureCount();
    GP_RETURN_IF_FAILED_RESULT(count);
    return gp::Ok(SafeModeInputs{count.Value(), (::GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0,
                                 config.Get(contracts::settings::general::kForceSafeMode),
                                 base::os::MeetsMinimumBuild(os, contracts::ids::kMinimumBuild), guard.Threshold()});
}

SafeModeDecision EvaluateSafeMode(const SafeModeInputs& inputs) noexcept
{
    using Reason = contracts::ipc::SafeModeReason;
    if (!inputs.buildSupported)
    {
        return {true, Reason::UnsupportedBuild};
    }
    if (inputs.crashCount >= inputs.threshold)
    {
        return {true, Reason::CrashLoop};
    }
    if (inputs.forceSafeMode)
    {
        return {true, Reason::UserForced};
    }
    if (inputs.shiftDown)
    {
        return {true, Reason::ShiftKey};
    }
    return {false, Reason::None};
}
} // namespace gp::engine::safety
