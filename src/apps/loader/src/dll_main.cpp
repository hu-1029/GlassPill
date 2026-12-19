#include "loader.h"

namespace gp::apps::loader
{
constinit HMODULE g_module = nullptr;
constinit LARGE_INTEGER g_dllEntry{};
} // namespace gp::apps::loader

BOOL WINAPI DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH)
    {
        // B11-S4 特许单次采样，锁内不初始化计时器或日志。
        ::QueryPerformanceCounter(&gp::apps::loader::g_dllEntry);
        ::DisableThreadLibraryCalls(module);
        gp::apps::loader::g_module = module;
    }
    return TRUE;
}
