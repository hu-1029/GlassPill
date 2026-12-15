#include "cli_options.h"

#include <gp/base/core/strings.h>

#include <cwchar>
#include <format>
#include <string_view>

namespace gp::tools::xaml_dump
{
namespace
{
constexpr std::string_view kUsage = R"(Usage: xaml_dump.exe [--filter <keyword>] [--out <path>] [--timeout <ms>]
  --filter <keyword>  Export only matching elements (type/name substring) and their ancestor chains.
  --out <path>        Write JSON output to the specified path (default: %LOCALAPPDATA%\GlassPill\dumps\xaml-<build>.<ubr>-<time>.json).
  --timeout <ms>      Wait timeout in milliseconds (default: 30000, max: 600000).
  -h, --help          Show this help message.
)";

bool ParsePositiveTimeout(std::wstring_view text, DWORD& outMs) noexcept
{
    if (text.empty())
    {
        return false;
    }
    uint64_t value = 0;
    for (const wchar_t ch : text)
    {
        if (ch < L'0' || ch > L'9')
        {
            return false;
        }
        value = value * 10ULL + static_cast<uint64_t>(ch - L'0');
        if (value > kMaxTimeoutMs)
        {
            return false;
        }
    }
    if (value == 0)
    {
        return false;
    }
    outMs = static_cast<DWORD>(value);
    return true;
}

bool TryExtractOptionValue(std::wstring_view arg, std::wstring_view name, int& index, int argc,
                           const wchar_t* const* argv, std::wstring_view& value, bool& matched) noexcept
{
    matched = false;
    if (arg == name)
    {
        matched = true;
        if (index + 1 >= argc)
        {
            return false;
        }
        value = argv[++index];
        return !value.empty();
    }
    if (arg.starts_with(name) && arg.size() > name.size() && arg[name.size()] == L'=')
    {
        matched = true;
        value = arg.substr(name.size() + 1);
        return !value.empty();
    }
    return true;
}
} // namespace

std::string_view GetUsageText() noexcept
{
    return kUsage;
}

CliParseResult ParseCliOptions(int argc, const wchar_t* const* argv)
{
    CliParseResult result;
    bool hasFilter = false;
    bool hasOut = false;
    bool hasTimeout = false;

    for (int i = 1; i < argc; ++i)
    {
        const std::wstring_view arg(argv[i]);
        if (arg == L"-h" || arg == L"--help")
        {
            result.status = CliParseStatus::Help;
            return result;
        }

        std::wstring_view value;
        bool matched = false;

        if (!TryExtractOptionValue(arg, L"--filter", i, argc, argv, value, matched))
        {
            result.status = CliParseStatus::Error;
            result.errorMessage = "Missing or empty value for --filter.";
            return result;
        }
        if (matched)
        {
            if (hasFilter)
            {
                result.status = CliParseStatus::Error;
                result.errorMessage = "Duplicate option: --filter.";
                return result;
            }
            hasFilter = true;
            result.options.filter.assign(value);
            continue;
        }

        if (!TryExtractOptionValue(arg, L"--out", i, argc, argv, value, matched))
        {
            result.status = CliParseStatus::Error;
            result.errorMessage = "Missing or empty value for --out.";
            return result;
        }
        if (matched)
        {
            if (hasOut)
            {
                result.status = CliParseStatus::Error;
                result.errorMessage = "Duplicate option: --out.";
                return result;
            }
            hasOut = true;
            result.options.outPath.assign(value);
            continue;
        }

        if (!TryExtractOptionValue(arg, L"--timeout", i, argc, argv, value, matched))
        {
            result.status = CliParseStatus::Error;
            result.errorMessage = "Missing or empty value for --timeout.";
            return result;
        }
        if (matched)
        {
            if (hasTimeout)
            {
                result.status = CliParseStatus::Error;
                result.errorMessage = "Duplicate option: --timeout.";
                return result;
            }
            DWORD timeoutMs = 0;
            if (!ParsePositiveTimeout(value, timeoutMs))
            {
                result.status = CliParseStatus::Error;
                result.errorMessage =
                    std::format("Invalid --timeout value (expected 1..{} ms).", static_cast<unsigned>(kMaxTimeoutMs));
                return result;
            }
            hasTimeout = true;
            result.options.timeoutMs = timeoutMs;
            continue;
        }

        result.status = CliParseStatus::Error;
        result.errorMessage = std::format("Unknown argument: {}", base::core::WideToUtf8(arg));
        return result;
    }

    return result;
}
} // namespace gp::tools::xaml_dump
