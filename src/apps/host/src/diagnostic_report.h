#pragma once

#include "host_ipc.h"

#include <string>

namespace gp::apps::host
{
[[nodiscard]] HRESULT ExportReport(DiagnosticRequest& request, std::wstring& destination) noexcept;
}
