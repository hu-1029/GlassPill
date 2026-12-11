#include <gp/base/config/migration.h>
#include <gp/base/log/log.h>

#include <utility>

namespace gp::base::config
{

void MigrationRunner::Register(uint32_t fromVersion, MigrationStep step) noexcept
{
    try
    {
        m_steps.insert_or_assign(fromVersion, std::move(step));
    }
    catch (...)
    {
    }
}

HRESULT MigrationRunner::Run(ConfigStore& store, uint32_t currentSchemaVersion) const noexcept
{
    const IConfigBackend* backend = store.Backend();
    if (backend == nullptr)
    {
        return E_POINTER;
    }

    uint32_t version = 0U;
    bool hasStoredVersion = false;
    const auto readRes = backend->Read(kSchemaVersionSetting.section, kSchemaVersionSetting.key);
    if (readRes.Ok())
    {
        if (const auto decoded = detail::DecodeSettingValue<uint32_t>(readRes.Value()); decoded.has_value())
        {
            version = *decoded;
            hasStoredVersion = true;
        }
    }
    else if (readRes.Error() != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
    {
        return readRes.Error();
    }

    // 全新存储中尚未记录 SchemaVersion 且未显式注册 0 号迁移时，直接写入目标版本
    if (!hasStoredVersion && !m_steps.contains(0U))
    {
        return store.Set(kSchemaVersionSetting, currentSchemaVersion);
    }

    if (version >= currentSchemaVersion)
    {
        return S_OK;
    }

    while (version < currentSchemaVersion)
    {
        const auto it = m_steps.find(version);
        if (it == m_steps.end() || !it->second)
        {
            GP_LOG_ERROR("config", "missing migration step from schema version {}", version);
            return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        }

        HRESULT stepHr = E_FAIL;
        try
        {
            stepHr = it->second(store);
        }
        catch (...)
        {
            stepHr = E_UNEXPECTED;
        }

        if (FAILED(stepHr))
        {
            GP_LOG_ERROR("config", "migration step {}->{} failed hr=0x{:08X}", version, version + 1U,
                         static_cast<uint32_t>(stepHr));
            return stepHr;
        }

        const uint32_t nextVersion = version + 1U;
        const HRESULT writeHr = store.Set(kSchemaVersionSetting, nextVersion);
        if (FAILED(writeHr))
        {
            return writeHr;
        }
        version = nextVersion;
    }

    return S_OK;
}

} // namespace gp::base::config
