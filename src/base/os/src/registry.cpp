#include <gp/base/os/registry.h>

#include <algorithm>
#include <limits>

namespace gp::base::os
{

namespace
{

constexpr int kMaxRegRetryCount = 8;
constexpr size_t kMaxEnumNameChars = 65536U;

REGSAM ApplyRegView(REGSAM access, RegView view) noexcept
{
    switch (view)
    {
    case RegView::Force64:
        return access | KEY_WOW64_64KEY;
    case RegView::Force32:
        return access | KEY_WOW64_32KEY;
    case RegView::Default:
    default:
        return access;
    }
}

gp::Result<std::wstring> CopyToNullTerminated(std::wstring_view text) noexcept
{
    try
    {
        return gp::Ok(std::wstring(text));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

} // namespace

gp::Result<RegKey> RegKey::Open(HKEY root, std::wstring_view subPath, REGSAM access, RegView view) noexcept
{
    if (root == nullptr)
    {
        return gp::Fail(E_INVALIDARG);
    }

    auto pathRes = CopyToNullTerminated(subPath);
    GP_RETURN_IF_FAILED_RESULT(pathRes);

    wil::unique_hkey handle;
    const LSTATUS status = ::RegOpenKeyExW(root, pathRes.Value().c_str(), 0, ApplyRegView(access, view), handle.put());
    if (status != ERROR_SUCCESS)
    {
        return gp::Fail(HRESULT_FROM_WIN32(status));
    }
    return gp::Ok(RegKey(std::move(handle)));
}

gp::Result<RegKey> RegKey::Create(HKEY root, std::wstring_view subPath, REGSAM access, RegView view) noexcept
{
    if (root == nullptr)
    {
        return gp::Fail(E_INVALIDARG);
    }

    auto pathRes = CopyToNullTerminated(subPath);
    GP_RETURN_IF_FAILED_RESULT(pathRes);

    wil::unique_hkey handle;
    const LSTATUS status = ::RegCreateKeyExW(root, pathRes.Value().c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE,
                                             ApplyRegView(access, view), nullptr, handle.put(), nullptr);
    if (status != ERROR_SUCCESS)
    {
        return gp::Fail(HRESULT_FROM_WIN32(status));
    }
    return gp::Ok(RegKey(std::move(handle)));
}

gp::Result<uint32_t> RegKey::ReadDword(std::wstring_view name) const noexcept
{
    if (!m_key.is_valid())
    {
        return gp::Fail(E_HANDLE);
    }

    auto nameRes = CopyToNullTerminated(name);
    GP_RETURN_IF_FAILED_RESULT(nameRes);

    DWORD value = 0;
    DWORD byteSize = sizeof(value);
    const LSTATUS status =
        ::RegGetValueW(m_key.get(), nullptr, nameRes.Value().c_str(), RRF_RT_REG_DWORD, nullptr, &value, &byteSize);
    if (status != ERROR_SUCCESS)
    {
        return gp::Fail(HRESULT_FROM_WIN32(status));
    }
    return gp::Ok(static_cast<uint32_t>(value));
}

gp::Result<uint64_t> RegKey::ReadQword(std::wstring_view name) const noexcept
{
    if (!m_key.is_valid())
    {
        return gp::Fail(E_HANDLE);
    }

    auto nameRes = CopyToNullTerminated(name);
    GP_RETURN_IF_FAILED_RESULT(nameRes);

    uint64_t value = 0;
    DWORD byteSize = sizeof(value);
    const LSTATUS status =
        ::RegGetValueW(m_key.get(), nullptr, nameRes.Value().c_str(), RRF_RT_REG_QWORD, nullptr, &value, &byteSize);
    if (status != ERROR_SUCCESS)
    {
        return gp::Fail(HRESULT_FROM_WIN32(status));
    }
    return gp::Ok(value);
}

gp::Result<std::wstring> RegKey::ReadString(std::wstring_view name) const noexcept
{
    if (!m_key.is_valid())
    {
        return gp::Fail(E_HANDLE);
    }

    auto nameRes = CopyToNullTerminated(name);
    GP_RETURN_IF_FAILED_RESULT(nameRes);

    constexpr DWORD kFlags = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND;
    DWORD byteSize = 0;
    LSTATUS status = ::RegGetValueW(m_key.get(), nullptr, nameRes.Value().c_str(), kFlags, nullptr, nullptr, &byteSize);
    if (status != ERROR_SUCCESS)
    {
        return gp::Fail(HRESULT_FROM_WIN32(status));
    }

    try
    {
        for (int attempt = 0; attempt < kMaxRegRetryCount; ++attempt)
        {
            const size_t wcharCapacity = (static_cast<size_t>(byteSize) + sizeof(wchar_t) - 1U) / sizeof(wchar_t);
            std::wstring buffer(wcharCapacity, L'\0');
            DWORD readBytes = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
            status = ::RegGetValueW(m_key.get(), nullptr, nameRes.Value().c_str(), kFlags, nullptr,
                                    buffer.empty() ? nullptr : buffer.data(), &readBytes);
            if (status == ERROR_MORE_DATA)
            {
                byteSize = readBytes;
                continue;
            }
            if (status != ERROR_SUCCESS)
            {
                return gp::Fail(HRESULT_FROM_WIN32(status));
            }

            buffer.resize(static_cast<size_t>(readBytes) / sizeof(wchar_t));
            while (!buffer.empty() && buffer.back() == L'\0')
            {
                buffer.pop_back();
            }
            return gp::Ok(std::move(buffer));
        }
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_MORE_DATA));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

gp::Result<std::vector<std::wstring>> RegKey::ReadMultiString(std::wstring_view name) const noexcept
{
    if (!m_key.is_valid())
    {
        return gp::Fail(E_HANDLE);
    }

    auto nameRes = CopyToNullTerminated(name);
    GP_RETURN_IF_FAILED_RESULT(nameRes);

    DWORD byteSize = 0;
    LSTATUS status =
        ::RegGetValueW(m_key.get(), nullptr, nameRes.Value().c_str(), RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &byteSize);
    if (status != ERROR_SUCCESS)
    {
        return gp::Fail(HRESULT_FROM_WIN32(status));
    }

    try
    {
        for (int attempt = 0; attempt < kMaxRegRetryCount; ++attempt)
        {
            const size_t wcharCapacity = (static_cast<size_t>(byteSize) + sizeof(wchar_t) - 1U) / sizeof(wchar_t);
            std::wstring raw(wcharCapacity, L'\0');
            DWORD readBytes = static_cast<DWORD>(raw.size() * sizeof(wchar_t));
            status = ::RegGetValueW(m_key.get(), nullptr, nameRes.Value().c_str(), RRF_RT_REG_MULTI_SZ, nullptr,
                                    raw.empty() ? nullptr : raw.data(), &readBytes);
            if (status == ERROR_MORE_DATA)
            {
                byteSize = readBytes;
                continue;
            }
            if (status != ERROR_SUCCESS)
            {
                return gp::Fail(HRESULT_FROM_WIN32(status));
            }

            const size_t wcharCount = static_cast<size_t>(readBytes) / sizeof(wchar_t);
            raw.resize(wcharCount);

            std::vector<std::wstring> items;
            size_t pos = 0;
            while (pos < wcharCount)
            {
                const size_t end = raw.find(L'\0', pos);
                if (end == std::wstring::npos)
                {
                    items.emplace_back(raw.substr(pos));
                    break;
                }
                if (end == pos)
                {
                    break;
                }
                items.emplace_back(raw.substr(pos, end - pos));
                pos = end + 1U;
            }
            return gp::Ok(std::move(items));
        }
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_MORE_DATA));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

gp::Result<std::vector<std::byte>> RegKey::ReadBinary(std::wstring_view name) const noexcept
{
    if (!m_key.is_valid())
    {
        return gp::Fail(E_HANDLE);
    }

    auto nameRes = CopyToNullTerminated(name);
    GP_RETURN_IF_FAILED_RESULT(nameRes);

    DWORD byteSize = 0;
    LSTATUS status =
        ::RegGetValueW(m_key.get(), nullptr, nameRes.Value().c_str(), RRF_RT_REG_BINARY, nullptr, nullptr, &byteSize);
    if (status != ERROR_SUCCESS)
    {
        return gp::Fail(HRESULT_FROM_WIN32(status));
    }

    try
    {
        for (int attempt = 0; attempt < kMaxRegRetryCount; ++attempt)
        {
            std::vector<std::byte> buffer(static_cast<size_t>(byteSize));
            DWORD readBytes = byteSize;
            status = ::RegGetValueW(m_key.get(), nullptr, nameRes.Value().c_str(), RRF_RT_REG_BINARY, nullptr,
                                    buffer.empty() ? nullptr : buffer.data(), &readBytes);
            if (status == ERROR_MORE_DATA)
            {
                byteSize = readBytes;
                continue;
            }
            if (status != ERROR_SUCCESS)
            {
                return gp::Fail(HRESULT_FROM_WIN32(status));
            }
            buffer.resize(static_cast<size_t>(readBytes));
            return gp::Ok(std::move(buffer));
        }
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_MORE_DATA));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

HRESULT RegKey::WriteDword(std::wstring_view name, uint32_t value) const noexcept
{
    if (!m_key.is_valid())
    {
        return E_HANDLE;
    }

    auto nameRes = CopyToNullTerminated(name);
    if (nameRes.Failed())
    {
        return nameRes.Error();
    }

    const DWORD raw = static_cast<DWORD>(value);
    const LSTATUS status = ::RegSetValueExW(m_key.get(), nameRes.Value().c_str(), 0, REG_DWORD,
                                            reinterpret_cast<const BYTE*>(&raw), sizeof(raw));
    return (status == ERROR_SUCCESS) ? S_OK : HRESULT_FROM_WIN32(status);
}

HRESULT RegKey::WriteQword(std::wstring_view name, uint64_t value) const noexcept
{
    if (!m_key.is_valid())
    {
        return E_HANDLE;
    }

    auto nameRes = CopyToNullTerminated(name);
    if (nameRes.Failed())
    {
        return nameRes.Error();
    }

    const LSTATUS status = ::RegSetValueExW(m_key.get(), nameRes.Value().c_str(), 0, REG_QWORD,
                                            reinterpret_cast<const BYTE*>(&value), sizeof(value));
    return (status == ERROR_SUCCESS) ? S_OK : HRESULT_FROM_WIN32(status);
}

HRESULT RegKey::WriteString(std::wstring_view name, std::wstring_view value) const noexcept
{
    if (!m_key.is_valid())
    {
        return E_HANDLE;
    }

    constexpr size_t kMaxWchars = (static_cast<size_t>((std::numeric_limits<DWORD>::max)()) / sizeof(wchar_t)) - 1U;
    if (value.size() > kMaxWchars)
    {
        return E_INVALIDARG;
    }

    auto nameRes = CopyToNullTerminated(name);
    if (nameRes.Failed())
    {
        return nameRes.Error();
    }

    auto valueRes = CopyToNullTerminated(value);
    if (valueRes.Failed())
    {
        return valueRes.Error();
    }

    const DWORD byteSize = static_cast<DWORD>((valueRes.Value().size() + 1U) * sizeof(wchar_t));
    const LSTATUS status = ::RegSetValueExW(m_key.get(), nameRes.Value().c_str(), 0, REG_SZ,
                                            reinterpret_cast<const BYTE*>(valueRes.Value().c_str()), byteSize);
    return (status == ERROR_SUCCESS) ? S_OK : HRESULT_FROM_WIN32(status);
}

HRESULT RegKey::WriteMultiString(std::wstring_view name, const std::vector<std::wstring>& values) const noexcept
{
    if (!m_key.is_valid())
    {
        return E_HANDLE;
    }

    auto nameRes = CopyToNullTerminated(name);
    if (nameRes.Failed())
    {
        return nameRes.Error();
    }

    try
    {
        std::wstring buffer;
        if (values.empty())
        {
            buffer.assign(2U, L'\0');
        }
        else
        {
            for (const auto& item : values)
            {
                buffer.append(item);
                buffer.push_back(L'\0');
            }
            buffer.push_back(L'\0');
        }

        constexpr size_t kMaxWchars = static_cast<size_t>((std::numeric_limits<DWORD>::max)()) / sizeof(wchar_t);
        if (buffer.size() > kMaxWchars)
        {
            return E_INVALIDARG;
        }

        const DWORD byteSize = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
        const LSTATUS status = ::RegSetValueExW(m_key.get(), nameRes.Value().c_str(), 0, REG_MULTI_SZ,
                                                reinterpret_cast<const BYTE*>(buffer.data()), byteSize);
        return (status == ERROR_SUCCESS) ? S_OK : HRESULT_FROM_WIN32(status);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

HRESULT RegKey::WriteBinary(std::wstring_view name, std::span<const std::byte> data) const noexcept
{
    if (!m_key.is_valid())
    {
        return E_HANDLE;
    }

    if (data.size() > static_cast<size_t>((std::numeric_limits<DWORD>::max)()))
    {
        return E_INVALIDARG;
    }

    auto nameRes = CopyToNullTerminated(name);
    if (nameRes.Failed())
    {
        return nameRes.Error();
    }

    const BYTE* rawPtr = data.empty() ? nullptr : reinterpret_cast<const BYTE*>(data.data());
    const LSTATUS status =
        ::RegSetValueExW(m_key.get(), nameRes.Value().c_str(), 0, REG_BINARY, rawPtr, static_cast<DWORD>(data.size()));
    return (status == ERROR_SUCCESS) ? S_OK : HRESULT_FROM_WIN32(status);
}

HRESULT RegKey::DeleteValue(std::wstring_view name) const noexcept
{
    if (!m_key.is_valid())
    {
        return E_HANDLE;
    }

    auto nameRes = CopyToNullTerminated(name);
    if (nameRes.Failed())
    {
        return nameRes.Error();
    }

    const LSTATUS status = ::RegDeleteValueW(m_key.get(), nameRes.Value().c_str());
    return (status == ERROR_SUCCESS) ? S_OK : HRESULT_FROM_WIN32(status);
}

HRESULT RegKey::DeleteSubTree(std::wstring_view subPath) const noexcept
{
    if (!m_key.is_valid())
    {
        return E_HANDLE;
    }

    if (subPath.empty())
    {
        const LSTATUS status = ::RegDeleteTreeW(m_key.get(), nullptr);
        return (status == ERROR_SUCCESS) ? S_OK : HRESULT_FROM_WIN32(status);
    }

    auto pathRes = CopyToNullTerminated(subPath);
    if (pathRes.Failed())
    {
        return pathRes.Error();
    }

    const LSTATUS status = ::RegDeleteTreeW(m_key.get(), pathRes.Value().c_str());
    return (status == ERROR_SUCCESS) ? S_OK : HRESULT_FROM_WIN32(status);
}

gp::Result<std::vector<std::wstring>> RegKey::EnumValueNames() const noexcept
{
    if (!m_key.is_valid())
    {
        return gp::Fail(E_HANDLE);
    }

    DWORD valueCount = 0;
    DWORD maxValueNameLen = 0;
    const LSTATUS infoStatus = ::RegQueryInfoKeyW(m_key.get(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                                  &valueCount, &maxValueNameLen, nullptr, nullptr, nullptr);
    if (infoStatus != ERROR_SUCCESS)
    {
        return gp::Fail(HRESULT_FROM_WIN32(infoStatus));
    }

    try
    {
        std::vector<std::wstring> names;
        names.reserve(static_cast<size_t>(valueCount));

        size_t bufCapacity = std::max<size_t>(static_cast<size_t>(maxValueNameLen) + 1U, 256U);
        std::wstring nameBuf(bufCapacity, L'\0');

        for (DWORD index = 0;;)
        {
            DWORD len = static_cast<DWORD>(nameBuf.size());
            const LSTATUS status =
                ::RegEnumValueW(m_key.get(), index, nameBuf.data(), &len, nullptr, nullptr, nullptr, nullptr);
            if (status == ERROR_NO_MORE_ITEMS)
            {
                break;
            }
            if (status == ERROR_MORE_DATA)
            {
                if (nameBuf.size() >= kMaxEnumNameChars)
                {
                    return gp::Fail(HRESULT_FROM_WIN32(ERROR_MORE_DATA));
                }
                nameBuf.resize(std::min<size_t>(nameBuf.size() * 2U, kMaxEnumNameChars));
                continue;
            }
            if (status != ERROR_SUCCESS)
            {
                return gp::Fail(HRESULT_FROM_WIN32(status));
            }
            names.emplace_back(nameBuf.data(), static_cast<size_t>(len));
            ++index;
        }
        return gp::Ok(std::move(names));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

gp::Result<std::vector<std::wstring>> RegKey::EnumSubKeyNames() const noexcept
{
    if (!m_key.is_valid())
    {
        return gp::Fail(E_HANDLE);
    }

    DWORD subKeyCount = 0;
    DWORD maxSubKeyLen = 0;
    const LSTATUS infoStatus = ::RegQueryInfoKeyW(m_key.get(), nullptr, nullptr, nullptr, &subKeyCount, &maxSubKeyLen,
                                                  nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
    if (infoStatus != ERROR_SUCCESS)
    {
        return gp::Fail(HRESULT_FROM_WIN32(infoStatus));
    }

    try
    {
        std::vector<std::wstring> names;
        names.reserve(static_cast<size_t>(subKeyCount));

        size_t bufCapacity = std::max<size_t>(static_cast<size_t>(maxSubKeyLen) + 1U, 256U);
        std::wstring nameBuf(bufCapacity, L'\0');

        for (DWORD index = 0;;)
        {
            DWORD len = static_cast<DWORD>(nameBuf.size());
            const LSTATUS status =
                ::RegEnumKeyExW(m_key.get(), index, nameBuf.data(), &len, nullptr, nullptr, nullptr, nullptr);
            if (status == ERROR_NO_MORE_ITEMS)
            {
                break;
            }
            if (status == ERROR_MORE_DATA)
            {
                if (nameBuf.size() >= kMaxEnumNameChars)
                {
                    return gp::Fail(HRESULT_FROM_WIN32(ERROR_MORE_DATA));
                }
                nameBuf.resize(std::min<size_t>(nameBuf.size() * 2U, kMaxEnumNameChars));
                continue;
            }
            if (status != ERROR_SUCCESS)
            {
                return gp::Fail(HRESULT_FROM_WIN32(status));
            }
            names.emplace_back(nameBuf.data(), static_cast<size_t>(len));
            ++index;
        }
        return gp::Ok(std::move(names));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

} // namespace gp::base::os
