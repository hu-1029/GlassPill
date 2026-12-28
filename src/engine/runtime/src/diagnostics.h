#pragma once

#include <gp/engine/runtime/runtime.h>

#include <string_view>

namespace gp::engine::runtime
{
HRESULT WriteDiagnostics(std::wstring_view directory, uint64_t sequence, const contracts::ipc::EngineSection& state,
                         const ServiceRegistry& services, const RuntimeOptions& options) noexcept;
}
