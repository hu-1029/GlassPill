#pragma once

#include <gp/services/displays/displays.h>

#include <set>
#include <span>

namespace gp::services::displays::detail
{
[[nodiscard]] gp::Result<uint64_t> DeviceKey(std::span<const uint8_t> edid) noexcept;
// 复制组共享同一逻辑桌面。相同序列号也不能用连接顺序消歧。
[[nodiscard]] HRESULT Normalize(ipc::DisplaySnapshot& snapshot, std::set<uint64_t>& conflicts) noexcept;
[[nodiscard]] ipc::DisplaySnapshot CaptureDesktop(ipc::DisplayEpoch epoch) noexcept;
} // namespace gp::services::displays::detail
