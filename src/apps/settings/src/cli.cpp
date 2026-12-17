#include "cli.h"

#include <gp/base/core/strings.h>

#include <string_view>

namespace gp::apps::settings
{

SettingsCliOptions ParseSettingsCommandLine(int argc, const wchar_t* const* argv) noexcept
{
    SettingsCliOptions options;
    if (argv == nullptr || argc <= 1)
    {
        return options;
    }

    for (int i = 1; i < argc; ++i)
    {
        if (argv[i] == nullptr)
        {
            continue;
        }
        const std::wstring_view arg(argv[i]);
        if (base::core::EqualsIgnoreCase(arg, L"--selftest") || base::core::EqualsIgnoreCase(arg, L"/selftest"))
        {
            options.selfTest = true;
        }
    }

    return options;
}

} // namespace gp::apps::settings
