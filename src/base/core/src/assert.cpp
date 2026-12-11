#include <gp/base/core/assert.h>
#include <gp/base/core/win32.h>

#include <cstdio>

namespace gp::base::core
{

void ReportAssertFailure(const char* expression, const char* file, int line, const char* function) noexcept
{
    const char* safeExpr = (expression != nullptr) ? expression : "";
    const char* safeFile = (file != nullptr) ? file : "";
    const char* safeFunc = (function != nullptr) ? function : "";

    wchar_t buffer[512] = {};
    ::_snwprintf_s(buffer, _TRUNCATE, L"[GP_ASSERT] Assertion failed: %hs (%hs:%d in %hs)\n", safeExpr, safeFile, line,
                   safeFunc);
    ::OutputDebugStringW(buffer);
}

} // namespace gp::base::core
