#include <gp/base/config/config_store.h>

namespace gp::base::config
{

namespace
{

inline constexpr Setting<uint32_t> kRevisionSetting{L"", L"Revision", 0U};

} // namespace

uint32_t ConfigStore::Revision() const noexcept
{
    return Get(kRevisionSetting);
}

HRESULT ConfigStore::BumpRevision() noexcept
{
    if (!m_backend)
    {
        return E_POINTER;
    }
    const uint32_t nextRevision = Revision() + 1U;
    return Set(kRevisionSetting, nextRevision);
}

} // namespace gp::base::config
