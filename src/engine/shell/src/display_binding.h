#pragma once

#include <gp/engine/shell/monitor.h>

namespace gp::engine::shell::detail
{
[[nodiscard]] gp::Result<DisplayBinding> ResolvePublishedBinding(
    const MonitorInfo& pending, const MONITORINFOEXW& current,
    const contracts::ipc::DisplaySnapshot& snapshot) noexcept;
} // namespace gp::engine::shell::detail
