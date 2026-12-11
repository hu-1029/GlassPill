#include <gp/base/core/strings.h>

#include <cstdint>
#include <limits>

namespace gp::base::core
{

namespace
{

constexpr size_t kMaxWin32IntLength = static_cast<size_t>((std::numeric_limits<int>::max)());

template <class CharT>
constexpr bool IsAsciiWhitespace(CharT ch) noexcept
{
    return ch == static_cast<CharT>(' ') || ch == static_cast<CharT>('\t') || ch == static_cast<CharT>('\r') ||
           ch == static_cast<CharT>('\n') || ch == static_cast<CharT>('\v') || ch == static_cast<CharT>('\f');
}

template <class CharT>
std::basic_string_view<CharT> TrimImpl(std::basic_string_view<CharT> text) noexcept
{
    while (!text.empty() && IsAsciiWhitespace(text.front()))
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && IsAsciiWhitespace(text.back()))
    {
        text.remove_suffix(1);
    }
    return text;
}

template <class CharT>
std::vector<std::basic_string_view<CharT>> SplitImpl(std::basic_string_view<CharT> text, CharT delimiter,
                                                     bool skipEmpty) noexcept
{
    if (text.empty())
    {
        return {};
    }

    try
    {
        std::vector<std::basic_string_view<CharT>> parts;
        size_t start = 0;
        while (start <= text.size())
        {
            const size_t pos = text.find(delimiter, start);
            const size_t len = (pos == std::basic_string_view<CharT>::npos) ? (text.size() - start) : (pos - start);
            const auto token = text.substr(start, len);
            if (!skipEmpty || !token.empty())
            {
                parts.push_back(token);
            }
            if (pos == std::basic_string_view<CharT>::npos)
            {
                break;
            }
            start = pos + 1;
        }
        return parts;
    }
    catch (...)
    {
        return {};
    }
}

constexpr wchar_t kHexUpper[] = L"0123456789ABCDEF";

void WriteHexBytes(wchar_t* dst, uint32_t value, size_t digitCount) noexcept
{
    for (size_t i = digitCount; i > 0; --i)
    {
        dst[i - 1] = kHexUpper[value & 0xFU];
        value >>= 4U;
    }
}

int ParseHexDigit(wchar_t ch) noexcept
{
    if (ch >= L'0' && ch <= L'9')
    {
        return static_cast<int>(ch - L'0');
    }
    if (ch >= L'a' && ch <= L'f')
    {
        return static_cast<int>(ch - L'a' + 10);
    }
    if (ch >= L'A' && ch <= L'F')
    {
        return static_cast<int>(ch - L'A' + 10);
    }
    return -1;
}

bool ParseHexValue(std::wstring_view slice, uint32_t& out) noexcept
{
    uint32_t value = 0;
    for (const wchar_t ch : slice)
    {
        const int nibble = ParseHexDigit(ch);
        if (nibble < 0)
        {
            return false;
        }
        value = (value << 4U) | static_cast<uint32_t>(nibble);
    }
    out = value;
    return true;
}

} // namespace

std::wstring Utf8ToWide(std::string_view utf8) noexcept
{
    if (utf8.empty() || utf8.size() > kMaxWin32IntLength)
    {
        return {};
    }

    const int srcLen = static_cast<int>(utf8.size());
    const int required = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), srcLen, nullptr, 0);
    if (required <= 0)
    {
        return {};
    }

    try
    {
        std::wstring result(static_cast<size_t>(required), L'\0');
        const int written =
            ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), srcLen, result.data(), required);
        if (written != required)
        {
            return {};
        }
        return result;
    }
    catch (...)
    {
        return {};
    }
}

std::string WideToUtf8(std::wstring_view wide) noexcept
{
    if (wide.empty() || wide.size() > kMaxWin32IntLength)
    {
        return {};
    }

    const int srcLen = static_cast<int>(wide.size());
    const int required =
        ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), srcLen, nullptr, 0, nullptr, nullptr);
    if (required <= 0)
    {
        return {};
    }

    try
    {
        std::string result(static_cast<size_t>(required), '\0');
        const int written = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), srcLen, result.data(),
                                                  required, nullptr, nullptr);
        if (written != required)
        {
            return {};
        }
        return result;
    }
    catch (...)
    {
        return {};
    }
}

bool EqualsIgnoreCase(std::wstring_view lhs, std::wstring_view rhs) noexcept
{
    if (lhs.size() != rhs.size())
    {
        return false;
    }
    if (lhs.empty())
    {
        return true;
    }
    if (lhs.size() > kMaxWin32IntLength)
    {
        return false;
    }

    const int len = static_cast<int>(lhs.size());
    return ::CompareStringOrdinal(lhs.data(), len, rhs.data(), len, TRUE) == CSTR_EQUAL;
}

bool StartsWith(std::wstring_view text, std::wstring_view prefix) noexcept
{
    return text.starts_with(prefix);
}

bool StartsWithIgnoreCase(std::wstring_view text, std::wstring_view prefix) noexcept
{
    if (prefix.size() > text.size())
    {
        return false;
    }
    return EqualsIgnoreCase(text.substr(0, prefix.size()), prefix);
}

bool EndsWith(std::wstring_view text, std::wstring_view suffix) noexcept
{
    return text.ends_with(suffix);
}

bool EndsWithIgnoreCase(std::wstring_view text, std::wstring_view suffix) noexcept
{
    if (suffix.size() > text.size())
    {
        return false;
    }
    return EqualsIgnoreCase(text.substr(text.size() - suffix.size()), suffix);
}

std::wstring_view Trim(std::wstring_view text) noexcept
{
    return TrimImpl(text);
}

std::string_view Trim(std::string_view text) noexcept
{
    return TrimImpl(text);
}

std::vector<std::wstring_view> Split(std::wstring_view text, wchar_t delimiter, bool skipEmpty) noexcept
{
    return SplitImpl(text, delimiter, skipEmpty);
}

std::vector<std::string_view> Split(std::string_view text, char delimiter, bool skipEmpty) noexcept
{
    return SplitImpl(text, delimiter, skipEmpty);
}

std::wstring ToLower(std::wstring_view text) noexcept
{
    if (text.empty() || text.size() > kMaxWin32IntLength)
    {
        return {};
    }

    const int srcLen = static_cast<int>(text.size());
    const int required = ::LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, text.data(), srcLen, nullptr, 0,
                                         nullptr, nullptr, 0);
    if (required <= 0)
    {
        return {};
    }

    try
    {
        std::wstring result(static_cast<size_t>(required), L'\0');
        const int written = ::LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, text.data(), srcLen, result.data(),
                                            required, nullptr, nullptr, 0);
        if (written != required)
        {
            return {};
        }
        return result;
    }
    catch (...)
    {
        return {};
    }
}

std::wstring FormatGuid(const GUID& guid) noexcept
{
    wchar_t buf[38] = {};
    buf[0] = L'{';
    WriteHexBytes(buf + 1, guid.Data1, 8);
    buf[9] = L'-';
    WriteHexBytes(buf + 10, guid.Data2, 4);
    buf[14] = L'-';
    WriteHexBytes(buf + 15, guid.Data3, 4);
    buf[19] = L'-';
    WriteHexBytes(buf + 20, guid.Data4[0], 2);
    WriteHexBytes(buf + 22, guid.Data4[1], 2);
    buf[24] = L'-';
    for (size_t i = 0; i < 6; ++i)
    {
        WriteHexBytes(buf + 25 + i * 2, guid.Data4[2 + i], 2);
    }
    buf[37] = L'}';

    try
    {
        return std::wstring(buf, 38);
    }
    catch (...)
    {
        return {};
    }
}

std::optional<GUID> ParseGuid(std::wstring_view text) noexcept
{
    if (text.size() == 38)
    {
        if (text.front() != L'{' || text.back() != L'}')
        {
            return std::nullopt;
        }
        text.remove_prefix(1);
        text.remove_suffix(1);
    }
    else if (text.size() != 36)
    {
        return std::nullopt;
    }

    if (text[8] != L'-' || text[13] != L'-' || text[18] != L'-' || text[23] != L'-')
    {
        return std::nullopt;
    }

    uint32_t data1 = 0;
    uint32_t data2 = 0;
    uint32_t data3 = 0;
    if (!ParseHexValue(text.substr(0, 8), data1) || !ParseHexValue(text.substr(9, 4), data2) ||
        !ParseHexValue(text.substr(14, 4), data3))
    {
        return std::nullopt;
    }

    GUID guid = {};
    guid.Data1 = static_cast<unsigned long>(data1);
    guid.Data2 = static_cast<unsigned short>(data2);
    guid.Data3 = static_cast<unsigned short>(data3);

    uint32_t byteVal = 0;
    if (!ParseHexValue(text.substr(19, 2), byteVal))
    {
        return std::nullopt;
    }
    guid.Data4[0] = static_cast<unsigned char>(byteVal);

    if (!ParseHexValue(text.substr(21, 2), byteVal))
    {
        return std::nullopt;
    }
    guid.Data4[1] = static_cast<unsigned char>(byteVal);

    for (size_t i = 0; i < 6; ++i)
    {
        if (!ParseHexValue(text.substr(24 + i * 2, 2), byteVal))
        {
            return std::nullopt;
        }
        guid.Data4[2 + i] = static_cast<unsigned char>(byteVal);
    }

    return guid;
}

} // namespace gp::base::core
