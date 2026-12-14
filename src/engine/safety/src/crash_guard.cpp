#include <gp/base/core/error.h>
#include <gp/base/log/log.h>
#include <gp/engine/safety/crash_guard.h>

namespace gp::engine::safety
{
namespace
{
constexpr base::config::Setting<uint32_t> kFailures{L"Runtime", L"ConsecutiveFailures", 0U};
}

CrashGuard::CrashGuard(base::config::ConfigStore& store, uint32_t threshold, uint32_t stableMs) noexcept
    : m_store(store), m_threshold(threshold), m_stableMs(stableMs)
{
}

CrashGuard::~CrashGuard() noexcept
{
    CancelTimer();
    if (m_timer)
    {
        ::CloseThreadpoolTimer(m_timer);
    }
}

void CrashGuard::CancelTimer() noexcept
{
    if (m_timer)
    {
        ::SetThreadpoolTimer(m_timer, nullptr, 0, 0);
        ::WaitForThreadpoolTimerCallbacks(m_timer, TRUE);
    }
}

gp::Result<uint32_t> CrashGuard::FailureCount() const noexcept
{
    // 只有首次启动的缺失值等于零，不能用 Get 的默认值掩盖读失败。
    const auto* backend = m_store.Backend();
    if (!backend)
    {
        return gp::Fail(E_POINTER);
    }
    const auto result = backend->Read(kFailures.section, kFailures.key);
    if (result.Failed())
    {
        if (result.Error() == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
        {
            return gp::Ok(0U);
        }
        return gp::Fail(result.Error());
    }
    if (const auto* value = std::get_if<uint32_t>(&result.Value()))
    {
        return gp::Ok(*value);
    }
    return gp::Fail(HRESULT_FROM_WIN32(ERROR_DATATYPE_MISMATCH));
}

bool CrashGuard::IsCrashLoop() const noexcept
{
    return FailureCount().ValueOr(m_threshold) >= m_threshold;
}

HRESULT CrashGuard::Arm() noexcept
{
    CancelTimer();
    if (!m_timer)
    {
        m_timer = ::CreateThreadpoolTimer(OnStable, this, nullptr);
        if (!m_timer)
        {
            return base::core::HResultFromLastError();
        }
    }
    const auto count = FailureCount();
    if (count.Failed())
    {
        return count.Error();
    }
    const uint32_t next = count.Value() == UINT32_MAX ? UINT32_MAX : count.Value() + 1U;
    const HRESULT hr = m_store.Set(kFailures, next);
    if (FAILED(hr))
    {
        return hr;
    }

    const auto ticks = static_cast<uint64_t>(-10000LL * m_stableMs);
    FILETIME due{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    ::SetThreadpoolTimer(m_timer, &due, 0, 0);
    return S_OK;
}

void CALLBACK CrashGuard::OnStable(PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER) noexcept
{
    // 单次定时器已经到期，不能在回调中调用 CancelTimer 等待自己。
    auto& guard = *static_cast<CrashGuard*>(context);
    const HRESULT hr = guard.m_store.Set(kFailures, 0U);
    if (FAILED(hr))
    {
        GP_LOG_ERROR("safety", "reset crash count failed: hr=0x{:08X}", static_cast<uint32_t>(hr));
    }
}

HRESULT CrashGuard::Disarm() noexcept
{
    CancelTimer();
    return m_store.Set(kFailures, 0U);
}
} // namespace gp::engine::safety
