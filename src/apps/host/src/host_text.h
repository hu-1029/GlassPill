#pragma once

#include <gp/base/i18n/i18n.h>

#include <string>
#include <string_view>

namespace gp::apps::host
{
// 宿主文案各含一个命名占位符，仅替换一次，避免把功能名里的花括号当成模板。
inline std::wstring FormatHostText(std::string_view key, std::wstring_view placeholder,
                                   std::wstring_view value) noexcept
{
    auto text = base::i18n::GetString(key);
    try
    {
        const auto pos = text.find(placeholder);
        if (pos != std::wstring::npos)
            text.replace(pos, placeholder.size(), value);
        return text;
    }
    catch (...)
    {
        return {};
    }
}
} // namespace gp::apps::host
