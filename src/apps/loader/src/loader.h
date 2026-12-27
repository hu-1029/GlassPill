#pragma once

#include <gp/base/core/win32.h>
#include <gp/engine/xaml/tap_factory.h>

#include <unknwn.h>

namespace gp::apps::loader
{
extern HMODULE g_module;
extern LARGE_INTEGER g_dllEntry;

HRESULT CreateShellService(REFIID iid, void** result);
void StartFromShellService();
void StartFromInjection(const std::shared_ptr<engine::xaml::ExternalConnection>& connection);
[[nodiscard]] bool CanStartFromInjection() noexcept;
[[nodiscard]] bool IsResident() noexcept;
void Shutdown() noexcept;
} // namespace gp::apps::loader
