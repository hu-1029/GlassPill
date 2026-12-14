#include <gp/base/core/win32.h>

extern "C" __declspec(dllexport) ULONGLONG WINAPI GpReadClock() noexcept
{
    return ::GetTickCount64();
}
