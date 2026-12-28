#include "diagnostic_archive.h"

#include <gp/base/core/strings.h>

#include <wil/result.h>

#include <array>
#include <limits>
#include <utility>

namespace gp::apps::host
{
namespace
{
constexpr auto kCrcTable = [] {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < table.size(); ++i)
    {
        auto crc = i;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1U) ? 0xedb88320U : 0U);
        table[i] = crc;
    }
    return table;
}();

uint32_t Crc32(std::string_view data) noexcept
{
    uint32_t crc = 0xffffffffU;
    for (const auto byte : data)
        crc = (crc >> 8) ^ kCrcTable[(crc ^ static_cast<uint8_t>(byte)) & 255U];
    return ~crc;
}

void Word(std::string& out, uint16_t n)
{
    out.push_back(static_cast<char>(n & 255U));
    out.push_back(static_cast<char>(n >> 8));
}

void Dword(std::string& out, uint32_t n)
{
    Word(out, static_cast<uint16_t>(n));
    Word(out, static_cast<uint16_t>(n >> 16));
}
} // namespace

std::string PrivacyNames::Redact(std::string_view utf8) const
{
    if (utf8.empty())
        return {};
    const auto text = base::core::Utf8ToWide(utf8);
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_NO_UNICODE_TRANSLATION), text.empty());
    struct Match
    {
        std::wstring_view name;
        std::wstring_view mask;
        size_t next = 0;
    };
    Match names[] = {{user, L"<USER>"}, {profile, L"<USER>"}, {computer, L"<PC>"}, {dnsHost, L"<PC>"}};
    // 对原文按序匹配，较长的配置目录名优先；占位符本身不参与后续替换。
    std::wstring output;
    size_t cursor = 0;
    while (cursor < text.size())
    {
        Match* first = nullptr;
        for (auto& item : names)
        {
            if (item.name.empty() || item.next == std::wstring::npos)
                continue;
            if (cursor == 0 || item.next < cursor)
            {
                const auto pos =
                    ::FindStringOrdinal(FIND_FROMSTART, text.data() + cursor, static_cast<int>(text.size() - cursor),
                                        item.name.data(), static_cast<int>(item.name.size()), TRUE);
                item.next = pos < 0 ? std::wstring::npos : cursor + static_cast<size_t>(pos);
            }
            if (item.next != std::wstring::npos &&
                (!first || item.next < first->next ||
                 (item.next == first->next && item.name.size() > first->name.size())))
                first = &item;
        }
        if (!first)
            break;
        output.append(text, cursor, first->next - cursor);
        output.append(first->mask);
        cursor = first->next + first->name.size();
    }
    output.append(text, cursor);
    auto result = base::core::WideToUtf8(output);
    THROW_HR_IF(E_FAIL, result.empty());
    return result;
}

void DiagnosticArchive::Add(std::string_view name, std::string_view contents)
{
    THROW_HR_IF(E_INVALIDARG, name.empty() || name.size() > UINT16_MAX || name.front() == '/' ||
                                  name.find_first_of("\\:") != std::string_view::npos ||
                                  name.find('\0') != std::string_view::npos ||
                                  name.find("..") != std::string_view::npos);
    // 包括中心目录和尾记录，拒绝溢出及需要 ZIP64 扩展的条目。
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE),
                m_count >= UINT16_MAX - 1U ||
                    m_data.size() + m_directory.size() + contents.size() + 2 * name.size() + 30 + 46 + 22 >=
                        UINT32_MAX);
    const auto start = static_cast<uint32_t>(m_data.size());
    const auto size = static_cast<uint32_t>(contents.size());
    const auto crc = Crc32(contents);
    const auto common = [&](std::string& out) {
        Word(out, 20);
        Word(out, 0x0800);
        Word(out, 0);
        Word(out, 0);
        Word(out, 0x21); // DOS 日期下限 1980-01-01，不带源文件时间。
        Dword(out, crc);
        Dword(out, size);
        Dword(out, size);
        Word(out, static_cast<uint16_t>(name.size()));
        Word(out, 0);
    };
    Dword(m_data, 0x04034b50);
    common(m_data);
    m_data.append(name).append(contents);
    Dword(m_directory, 0x02014b50);
    Word(m_directory, 20);
    common(m_directory);
    Word(m_directory, 0);
    Word(m_directory, 0);
    Word(m_directory, 0);
    Dword(m_directory, 0);
    Dword(m_directory, start);
    m_directory.append(name);
    ++m_count;
}

std::string DiagnosticArchive::Finish() &&
{
    const auto start = static_cast<uint32_t>(m_data.size());
    m_data.append(m_directory);
    Dword(m_data, 0x06054b50);
    Word(m_data, 0);
    Word(m_data, 0);
    Word(m_data, static_cast<uint16_t>(m_count));
    Word(m_data, static_cast<uint16_t>(m_count));
    Dword(m_data, static_cast<uint32_t>(m_directory.size()));
    Dword(m_data, start);
    Word(m_data, 0);
    return std::move(m_data);
}
} // namespace gp::apps::host
