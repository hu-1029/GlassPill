#include "loader.h"

namespace gp::apps::loader
{
constinit HMODULE g_module = nullptr;
} // namespace gp::apps::loader

BOOL WINAPI DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        ::DisableThreadLibraryCalls(module);
        gp::apps::loader::g_module = module;
    }
    return TRUE;
}
