#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>
#include <gp/base/pe/symbol_cache.h>

#include "file_io.h"

#include <charconv>
#include <format>
#include <utility>

namespace gp::base::pe
{

namespace
{

constexpr std::string_view kCacheHeaderLine = "GPSYMCACHE 1";
constexpr std::string_view kCrcLinePrefix = "#crc32 ";

bool ContainsForbiddenCharsWide(std::wstring_view text) noexcept
{
    for (const wchar_t ch : text)
    {
        if (ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == L'\0')
        {
            return true;
        }
    }
    return false;
}

bool ContainsForbiddenCharsUtf8(std::string_view text) noexcept
{
    for (const char ch : text)
    {
        if (ch == '\t' || ch == '\r' || ch == '\n' || ch == '\0')
        {
            return true;
        }
    }
    return false;
}

std::string_view StripTrailingCr(std::string_view line) noexcept
{
    if (!line.empty() && line.back() == '\r')
    {
        line.remove_suffix(1U);
    }
    return line;
}

std::optional<uint32_t> ParseExactHexU32(std::string_view text) noexcept
{
    if (text.empty() || text.size() > 8U)
    {
        return std::nullopt;
    }
    for (const char ch : text)
    {
        const bool isHex = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F');
        if (!isHex)
        {
            return std::nullopt;
        }
    }

    uint32_t value = 0U;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
    if (ec != std::errc{} || ptr != (text.data() + text.size()))
    {
        return std::nullopt;
    }
    return value;
}

} // namespace

SymbolCache SymbolCache::MakeDegradedResult(CacheLoadStatus status, std::string reason, CacheLoadStatus* outStatus,
                                            std::string* outReason) noexcept
{
    if (status != CacheLoadStatus::FileNotFound && status != CacheLoadStatus::Ok)
    {
        GP_LOG_WARN("pe", "symbol cache load degraded: {}", reason);
    }

    if (outStatus != nullptr)
    {
        *outStatus = status;
    }
    if (outReason != nullptr)
    {
        try
        {
            *outReason = reason;
        }
        catch (...)
        {
        }
    }

    SymbolCache empty;
    empty.m_loadStatus = status;
    empty.m_loadError = std::move(reason);
    return empty;
}

SymbolCache SymbolCache::Load(std::wstring_view path, CacheLoadStatus* outStatus, std::string* outReason) noexcept
{
    if (outStatus != nullptr)
    {
        *outStatus = CacheLoadStatus::Ok;
    }
    if (outReason != nullptr)
    {
        outReason->clear();
    }

    auto readRes = detail::ReadUtf8File(path);
    if (readRes.Failed())
    {
        const HRESULT hr = readRes.Error();
        const bool notFound =
            (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND));
        if (notFound)
        {
            return MakeDegradedResult(CacheLoadStatus::FileNotFound, "cache file not found", outStatus,
                                             outReason);
        }
        return MakeDegradedResult(CacheLoadStatus::IoError, "failed to read cache file", outStatus, outReason);
    }

    const std::string& raw = readRes.Value();
    std::string_view view(raw);

    // 剥离末尾换行以定位最后一行 "#crc32 <hex>"，CRC32 校验区间严格覆盖从字节 0 到 "#crc32 " 起始处
    while (!view.empty() && (view.back() == '\n' || view.back() == '\r'))
    {
        view.remove_suffix(1U);
    }

    const size_t lastLfPos = view.rfind('\n');
    if (lastLfPos == std::string_view::npos)
    {
        return MakeDegradedResult(CacheLoadStatus::MissingCrc, "missing header or crc32 trailer", outStatus,
                                         outReason);
    }

    const std::string_view trailerLine = StripTrailingCr(view.substr(lastLfPos + 1U));
    if (!trailerLine.starts_with(kCrcLinePrefix))
    {
        return MakeDegradedResult(CacheLoadStatus::MissingCrc, "missing #crc32 trailer line", outStatus,
                                         outReason);
    }

    const auto expectedCrc = ParseExactHexU32(trailerLine.substr(kCrcLinePrefix.size()));
    if (!expectedCrc.has_value())
    {
        return MakeDegradedResult(CacheLoadStatus::MissingCrc, "invalid #crc32 hex value", outStatus, outReason);
    }

    const std::string_view bodyWithFinalNewline = std::string_view(raw).substr(0U, lastLfPos + 1U);
    const uint32_t actualCrc = detail::ComputeCrc32(bodyWithFinalNewline);
    if (actualCrc != *expectedCrc)
    {
        std::string msg = "crc32 mismatch";
        try
        {
            msg = std::format("crc32 mismatch: expected {:08X}, actual {:08X}", *expectedCrc, actualCrc);
        }
        catch (...)
        {
        }
        return MakeDegradedResult(CacheLoadStatus::CrcMismatch, std::move(msg), outStatus, outReason);
    }

    // 逐行解析首行头部与 "<cacheKey>\t<symbolName>\t<rva>" 记录
    const std::string_view bodyLines = view.substr(0U, lastLfPos);
    const size_t firstLf = bodyLines.find('\n');
    const std::string_view headerLine =
        StripTrailingCr(firstLf == std::string_view::npos ? bodyLines : bodyLines.substr(0U, firstLf));
    if (headerLine != kCacheHeaderLine)
    {
        return MakeDegradedResult(CacheLoadStatus::InvalidHeader, "invalid GPSYMCACHE header", outStatus,
                                         outReason);
    }

    SymbolCache loaded;
    if (firstLf == std::string_view::npos)
    {
        return loaded;
    }

    size_t cursor = firstLf + 1U;
    while (cursor <= bodyLines.size())
    {
        const size_t nextLf = bodyLines.find('\n', cursor);
        const std::string_view rawLine =
            nextLf == std::string_view::npos ? bodyLines.substr(cursor) : bodyLines.substr(cursor, nextLf - cursor);
        const std::string_view line = StripTrailingCr(rawLine);

        if (!line.empty())
        {
            const size_t tab1 = line.find('\t');
            const size_t tab2 = (tab1 == std::string_view::npos) ? std::string_view::npos : line.find('\t', tab1 + 1U);
            if (tab1 == std::string_view::npos || tab2 == std::string_view::npos ||
                line.find('\t', tab2 + 1U) != std::string_view::npos)
            {
                return MakeDegradedResult(CacheLoadStatus::MalformedLine, "malformed cache entry columns",
                                                 outStatus, outReason);
            }

            const std::string_view keyUtf8 = line.substr(0U, tab1);
            const std::string_view symUtf8 = line.substr(tab1 + 1U, tab2 - tab1 - 1U);
            const std::string_view rvaText = line.substr(tab2 + 1U);

            const std::wstring wideKey = gp::base::core::Utf8ToWide(keyUtf8);
            const auto rvaVal = ParseExactHexU32(rvaText);
            if (wideKey.empty() || symUtf8.empty() || !rvaVal.has_value())
            {
                return MakeDegradedResult(CacheLoadStatus::MalformedLine, "invalid cache entry value", outStatus,
                                                 outReason);
            }

            const HRESULT insHr = loaded.Insert(wideKey, symUtf8, *rvaVal);
            if (FAILED(insHr))
            {
                return MakeDegradedResult(CacheLoadStatus::MalformedLine, "failed to insert cache entry",
                                                 outStatus, outReason);
            }
        }

        if (nextLf == std::string_view::npos)
        {
            break;
        }
        cursor = nextLf + 1U;
    }

    return loaded;
}

HRESULT SymbolCache::Save(std::wstring_view path, std::wstring_view mutexName) const noexcept
{
    if (path.empty() || path.find(L'\0') != std::wstring_view::npos)
    {
        return E_INVALIDARG;
    }

    detail::ScopedNamedMutex lock;
    const HRESULT lockHr = lock.Acquire(mutexName);
    if (FAILED(lockHr))
    {
        return lockHr;
    }

    try
    {
        std::string buffer;
        buffer.append(kCacheHeaderLine);
        buffer.push_back('\n');

        for (const auto& [cacheKey, symbolMap] : m_entries)
        {
            const std::string keyUtf8 = gp::base::core::WideToUtf8(cacheKey);
            if (keyUtf8.empty())
            {
                return E_INVALIDARG;
            }

            for (const auto& [symbolName, rva] : symbolMap)
            {
                buffer.append(keyUtf8);
                buffer.push_back('\t');
                buffer.append(symbolName);
                buffer.push_back('\t');
                buffer.append(std::format("{:08X}\n", rva));
            }
        }

        const uint32_t crc = detail::ComputeCrc32(buffer);
        buffer.append(std::format("{}{:08X}\n", kCrcLinePrefix, crc));

        return detail::WriteUtf8FileAtomically(path, buffer);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

std::optional<uint32_t> SymbolCache::Lookup(std::wstring_view cacheKey, std::string_view symbolName) const noexcept
{
    const auto modIt = m_entries.find(cacheKey);
    if (modIt == m_entries.end())
    {
        return std::nullopt;
    }

    const auto symIt = modIt->second.find(symbolName);
    if (symIt == modIt->second.end())
    {
        return std::nullopt;
    }

    return symIt->second;
}

HRESULT SymbolCache::Insert(std::wstring_view cacheKey, std::string_view symbolName, uint32_t rva) noexcept
{
    if (cacheKey.empty() || symbolName.empty() || ContainsForbiddenCharsWide(cacheKey) ||
        ContainsForbiddenCharsUtf8(symbolName))
    {
        return E_INVALIDARG;
    }

    try
    {
        auto modIt = m_entries.find(cacheKey);
        if (modIt == m_entries.end())
        {
            modIt = m_entries.emplace(std::wstring(cacheKey), SymbolMap{}).first;
        }

        auto symIt = modIt->second.find(symbolName);
        if (symIt == modIt->second.end())
        {
            modIt->second.emplace(std::string(symbolName), rva);
        }
        else
        {
            symIt->second = rva;
        }
        return S_OK;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

size_t SymbolCache::RemoveModule(std::wstring_view cacheKey) noexcept
{
    const auto modIt = m_entries.find(cacheKey);
    if (modIt == m_entries.end())
    {
        return 0U;
    }

    const size_t count = modIt->second.size();
    m_entries.erase(modIt);
    return count;
}

size_t SymbolCache::Size() const noexcept
{
    size_t total = 0U;
    for (const auto& [cacheKey, symbolMap] : m_entries)
    {
        (void)cacheKey;
        total += symbolMap.size();
    }
    return total;
}

} // namespace gp::base::pe
