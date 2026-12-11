#include <gp/base/config/backend.h>
#include <gp/base/os/registry.h>

#include <map>
#include <mutex>
#include <string>
#include <utility>

namespace gp::base::config
{

namespace
{

class MemoryBackend final : public IConfigBackend
{
  public:
    gp::Result<ConfigValue> Read(std::wstring_view section, std::wstring_view key) const noexcept override
    {
        try
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            const auto it = m_entries.find(std::make_pair(std::wstring(section), std::wstring(key)));
            if (it == m_entries.end())
            {
                return gp::Fail(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
            }
            return gp::Ok(it->second);
        }
        catch (...)
        {
            return gp::Fail(E_OUTOFMEMORY);
        }
    }

    HRESULT Write(std::wstring_view section, std::wstring_view key, const ConfigValue& value) noexcept override
    {
        try
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_entries.insert_or_assign(std::make_pair(std::wstring(section), std::wstring(key)), value);
            return S_OK;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    HRESULT Delete(std::wstring_view section, std::wstring_view key) noexcept override
    {
        try
        {
            const std::lock_guard<std::mutex> lock(m_mutex);
            const auto erased = m_entries.erase(std::make_pair(std::wstring(section), std::wstring(key)));
            return (erased > 0U) ? S_OK : HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

  private:
    mutable std::mutex m_mutex;
    std::map<std::pair<std::wstring, std::wstring>, ConfigValue> m_entries;
};

class RegistryBackend final : public IConfigBackend
{
  public:
    RegistryBackend(HKEY root, std::wstring rootPath) noexcept : m_root(root), m_rootPath(std::move(rootPath)) {}

    gp::Result<ConfigValue> Read(std::wstring_view section, std::wstring_view key) const noexcept override
    {
        if (m_root == nullptr)
        {
            return gp::Fail(E_INVALIDARG);
        }

        try
        {
            const std::wstring subPath = ResolveSubPath(section);
            auto keyRes = gp::base::os::RegKey::Open(m_root, subPath, KEY_READ);
            if (keyRes.Failed())
            {
                return gp::Fail(keyRes.Error());
            }

            const gp::base::os::RegKey& regKey = keyRes.Value();
            const std::wstring valueName(key);
            DWORD valueType = REG_NONE;
            const LSTATUS status =
                ::RegQueryValueExW(regKey.Get(), valueName.c_str(), nullptr, &valueType, nullptr, nullptr);
            if (status != ERROR_SUCCESS)
            {
                return gp::Fail(HRESULT_FROM_WIN32(status));
            }

            if (valueType == REG_DWORD)
            {
                auto dwordRes = regKey.ReadDword(key);
                GP_RETURN_IF_FAILED_RESULT(dwordRes);
                return gp::Ok(ConfigValue(dwordRes.Value()));
            }
            if (valueType == REG_SZ || valueType == REG_EXPAND_SZ)
            {
                auto strRes = regKey.ReadString(key);
                GP_RETURN_IF_FAILED_RESULT(strRes);
                return gp::Ok(ConfigValue(std::move(strRes).Value()));
            }
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_DATATYPE_MISMATCH));
        }
        catch (...)
        {
            return gp::Fail(E_OUTOFMEMORY);
        }
    }

    HRESULT Write(std::wstring_view section, std::wstring_view key, const ConfigValue& value) noexcept override
    {
        if (m_root == nullptr)
        {
            return E_INVALIDARG;
        }

        try
        {
            const std::wstring subPath = ResolveSubPath(section);
            auto keyRes = gp::base::os::RegKey::Create(m_root, subPath, KEY_SET_VALUE);
            if (keyRes.Failed())
            {
                return keyRes.Error();
            }

            const gp::base::os::RegKey& regKey = keyRes.Value();
            return std::visit(
                [&](const auto& v) noexcept -> HRESULT {
                    using ValueT = std::decay_t<decltype(v)>;
                    if constexpr (std::same_as<ValueT, bool>)
                    {
                        return regKey.WriteDword(key, v ? 1U : 0U);
                    }
                    else if constexpr (std::same_as<ValueT, int32_t>)
                    {
                        return regKey.WriteDword(key, static_cast<uint32_t>(v));
                    }
                    else if constexpr (std::same_as<ValueT, uint32_t>)
                    {
                        return regKey.WriteDword(key, v);
                    }
                    else if constexpr (std::same_as<ValueT, std::wstring>)
                    {
                        return regKey.WriteString(key, v);
                    }
                },
                value);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    HRESULT Delete(std::wstring_view section, std::wstring_view key) noexcept override
    {
        if (m_root == nullptr)
        {
            return E_INVALIDARG;
        }

        try
        {
            const std::wstring subPath = ResolveSubPath(section);
            auto keyRes = gp::base::os::RegKey::Open(m_root, subPath, KEY_SET_VALUE);
            if (keyRes.Failed())
            {
                return keyRes.Error();
            }
            return keyRes.Value().DeleteValue(key);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

  private:
    [[nodiscard]] std::wstring ResolveSubPath(std::wstring_view section) const
    {
        if (section.empty())
        {
            return m_rootPath;
        }
        if (m_rootPath.empty())
        {
            return std::wstring(section);
        }

        std::wstring combined = m_rootPath;
        if (combined.back() != L'\\')
        {
            combined.push_back(L'\\');
        }
        combined.append(section);
        return combined;
    }

    HKEY m_root = nullptr;
    std::wstring m_rootPath;
};

} // namespace

std::unique_ptr<IConfigBackend> CreateRegistryBackend(HKEY root, std::wstring rootPath) noexcept
{
    try
    {
        return std::make_unique<RegistryBackend>(root, std::move(rootPath));
    }
    catch (...)
    {
        return nullptr;
    }
}

std::unique_ptr<IConfigBackend> CreateMemoryBackend() noexcept
{
    try
    {
        return std::make_unique<MemoryBackend>();
    }
    catch (...)
    {
        return nullptr;
    }
}

} // namespace gp::base::config
