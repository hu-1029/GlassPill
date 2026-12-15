#pragma once

#include <gp/base/core/win32.h>

#include "protocol.h"

#include <string>
#include <string_view>

namespace gp::tools::xaml_dump
{
struct CliOptions
{
    std::wstring filter;
    std::wstring outPath;
    DWORD timeoutMs = kDefaultTimeoutMs;
};

enum class CliParseStatus
{
    Ok,
    Help,
    Error,
};

struct CliParseResult
{
    CliParseStatus status = CliParseStatus::Ok;
    CliOptions options;
    std::string errorMessage;
};

[[nodiscard]] std::string_view GetUsageText() noexcept;
[[nodiscard]] CliParseResult ParseCliOptions(int argc, const wchar_t* const* argv);
} // namespace gp::tools::xaml_dump
