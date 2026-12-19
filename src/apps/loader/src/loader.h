#pragma once

#include <gp/base/core/win32.h>

#include <unknwn.h>

namespace gp::apps::loader
{
extern HMODULE g_module;
extern LARGE_INTEGER g_dllEntry;

HRESULT CreateShellService(REFIID iid, void** result);
void StartFromShellService();
void StartFromInjection();
[[nodiscard]] bool IsResident() noexcept;
void Shutdown() noexcept;
} // namespace gp::apps::loader
