#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>
#include <gp/base/pe/symbol_request.h>

#include "file_io.h"

#include <utility>

namespace gp::base::pe
{

namespace
{

constexpr std::string_view kRequestHeaderLine = "GPSYMREQ 1";

bool HasControlCharsWide(std::wstring_view text) noexcept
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

bool HasControlCharsUtf8(std::string_view text) noexcept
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

bool IsValidRequestItem(const SymbolRequest& item) noexcept
{
    if (item.modulePath.empty() || item.cacheKey.empty() || item.symbolName.empty())
    {
        return false;
    }
    return !HasControlCharsWide(item.modulePath) && !HasControlCharsWide(item.cacheKey) &&
           !HasControlCharsUtf8(item.symbolName);
}

bool IsSameRequest(const SymbolRequest& lhs, const SymbolRequest& rhs) noexcept
{
    return lhs.symbolName == rhs.symbolName && lhs.cacheKey == rhs.cacheKey &&
           gp::base::core::EqualsIgnoreCase(lhs.modulePath, rhs.modulePath);
}

std::string_view TrimTrailingCr(std::string_view line) noexcept
{
    if (!line.empty() && line.back() == '\r')
    {
        line.remove_suffix(1U);
    }
    return line;
}

gp::Result<std::vector<SymbolRequest>> ParseRequestContent(std::string_view content) noexcept
{
    try
    {
        std::vector<SymbolRequest> items;
        if (content.empty())
        {
            return gp::Ok(std::move(items));
        }

        const size_t firstLf = content.find('\n');
        const std::string_view header =
            TrimTrailingCr(firstLf == std::string_view::npos ? content : content.substr(0U, firstLf));
        if (header != kRequestHeaderLine)
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        }

        if (firstLf == std::string_view::npos)
        {
            return gp::Ok(std::move(items));
        }

        size_t cursor = firstLf + 1U;
        while (cursor <= content.size())
        {
            const size_t nextLf = content.find('\n', cursor);
            const std::string_view rawLine =
                nextLf == std::string_view::npos ? content.substr(cursor) : content.substr(cursor, nextLf - cursor);
            const std::string_view line = TrimTrailingCr(rawLine);

            if (!line.empty())
            {
                const size_t tab1 = line.find('\t');
                const size_t tab2 =
                    (tab1 == std::string_view::npos) ? std::string_view::npos : line.find('\t', tab1 + 1U);
                if (tab1 == std::string_view::npos || tab2 == std::string_view::npos ||
                    line.find('\t', tab2 + 1U) != std::string_view::npos)
                {
                    return gp::Fail(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
                }

                const std::wstring modPath = gp::base::core::Utf8ToWide(line.substr(0U, tab1));
                const std::wstring key = gp::base::core::Utf8ToWide(line.substr(tab1 + 1U, tab2 - tab1 - 1U));
                const std::string_view sym = line.substr(tab2 + 1U);
                if (modPath.empty() || key.empty() || sym.empty())
                {
                    return gp::Fail(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
                }

                items.push_back({modPath, key, std::string(sym)});
            }

            if (nextLf == std::string_view::npos)
            {
                break;
            }
            cursor = nextLf + 1U;
        }

        return gp::Ok(std::move(items));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

gp::Result<std::string> SerializeRequests(std::span<const SymbolRequest> items) noexcept
{
    try
    {
        std::string out;
        out.append(kRequestHeaderLine);
        out.push_back('\n');

        for (const auto& item : items)
        {
            const std::string pathUtf8 = gp::base::core::WideToUtf8(item.modulePath);
            const std::string keyUtf8 = gp::base::core::WideToUtf8(item.cacheKey);
            if (pathUtf8.empty() || keyUtf8.empty())
            {
                return gp::Fail(E_INVALIDARG);
            }

            out.append(pathUtf8);
            out.push_back('\t');
            out.append(keyUtf8);
            out.push_back('\t');
            out.append(item.symbolName);
            out.push_back('\n');
        }

        return gp::Ok(std::move(out));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

} // namespace

gp::Result<std::vector<SymbolRequest>> ReadRequests(std::wstring_view path, std::wstring_view mutexName) noexcept
{
    if (path.empty() || path.find(L'\0') != std::wstring_view::npos)
    {
        return gp::Fail(E_INVALIDARG);
    }

    detail::ScopedNamedMutex lock;
    const HRESULT lockHr = lock.Acquire(mutexName);
    if (FAILED(lockHr))
    {
        return gp::Fail(lockHr);
    }

    auto readRes = detail::ReadUtf8File(path);
    if (readRes.Failed())
    {
        const HRESULT hr = readRes.Error();
        if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND))
        {
            return gp::Ok(std::vector<SymbolRequest>{});
        }
        return gp::Fail(hr);
    }

    return ParseRequestContent(readRes.Value());
}

HRESULT AppendRequests(std::wstring_view path, std::span<const SymbolRequest> items,
                       std::wstring_view mutexName) noexcept
{
    if (path.empty() || path.find(L'\0') != std::wstring_view::npos)
    {
        return E_INVALIDARG;
    }

    for (const auto& item : items)
    {
        if (!IsValidRequestItem(item))
        {
            return E_INVALIDARG;
        }
    }

    if (items.empty())
    {
        return S_OK;
    }

    detail::ScopedNamedMutex lock;
    const HRESULT lockHr = lock.Acquire(mutexName);
    if (FAILED(lockHr))
    {
        return lockHr;
    }

    try
    {
        std::vector<SymbolRequest> merged;
        auto existingFile = detail::ReadUtf8File(path);
        if (existingFile.Ok())
        {
            auto parsed = ParseRequestContent(existingFile.Value());
            if (parsed.Ok())
            {
                for (auto& existingItem : parsed.Value())
                {
                    bool duplicate = false;
                    for (const auto& kept : merged)
                    {
                        if (IsSameRequest(kept, existingItem))
                        {
                            duplicate = true;
                            break;
                        }
                    }
                    if (!duplicate)
                    {
                        merged.push_back(std::move(existingItem));
                    }
                }
            }
            else
            {
                GP_LOG_WARN("pe", "corrupt symbol request file overwritten during append");
            }
        }
        else
        {
            const HRESULT hr = existingFile.Error();
            if (hr != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) && hr != HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND))
            {
                return hr;
            }
        }

        for (const auto& incoming : items)
        {
            bool duplicate = false;
            for (const auto& kept : merged)
            {
                if (IsSameRequest(kept, incoming))
                {
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate)
            {
                merged.push_back(incoming);
            }
        }

        auto serialized = SerializeRequests(merged);
        if (serialized.Failed())
        {
            return serialized.Error();
        }

        return detail::WriteUtf8FileAtomically(path, serialized.Value());
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

HRESULT ClearRequests(std::wstring_view path, std::wstring_view mutexName) noexcept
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
        const std::wstring pathStr(path);
        const DWORD attrs = ::GetFileAttributesW(pathStr.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES)
        {
            const DWORD err = ::GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            {
                return S_OK;
            }
        }

        auto serialized = SerializeRequests({});
        if (serialized.Failed())
        {
            return serialized.Error();
        }
        return detail::WriteUtf8FileAtomically(path, serialized.Value());
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

} // namespace gp::base::pe
