#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>
#include <gp/contracts/settings/general.h>
#include <gp/contracts/settings/updates.h>
#include <gp/services/updater/client.h>
#include <gp/version.h>

#include <wil/resource.h>
#include <wil/result.h>

#include <mutex>

namespace gp::services::updater
{
using base::config::ConfigStore;
using std::chrono::duration_cast;
using std::chrono::seconds;
using std::chrono::system_clock;
namespace general = contracts::settings::general;
namespace updates = contracts::settings::updates;

namespace
{
// 只有尚未配置才用默认值，读取失败不能把禁用状态或已有冷却误判成首次检查。
template <class T>
Result<T> ReadScheduleValue(const ConfigStore& store, const base::config::Setting<T>& setting) noexcept
{
    if (!store.Backend())
        return Fail(E_POINTER);
    const auto raw = store.Backend()->Read(setting.section, setting.key);
    if (!raw)
    {
        if (raw.Error() == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
            return setting.defaultValue;
        return Fail(raw.Error());
    }
    const auto decoded = base::config::detail::DecodeSettingValue<T>(raw.Value());
    if (!decoded)
        return Fail(HRESULT_FROM_WIN32(ERROR_DATATYPE_MISMATCH));
    return *decoded;
}
} // namespace

Result<seconds> ReserveBackgroundCheck(ConfigStore& store, uint32_t nowUtc) noexcept
{
    const auto enabled = ReadScheduleValue(store, general::kCheckUpdates);
    GP_RETURN_IF_FAILED_RESULT(enabled);
    if (!enabled.Value())
        return seconds(kCheckInterval);
    if (!nowUtc)
        return Fail(E_INVALIDARG);

    const auto timestamp = ReadScheduleValue(store, updates::kLastCheckUtc);
    GP_RETURN_IF_FAILED_RESULT(timestamp);
    const auto last = timestamp.Value();
    if (last && last <= nowUtc)
    {
        const seconds elapsed(nowUtc - last);
        if (elapsed < kCheckInterval)
            return kCheckInterval - elapsed;
    }

    // 系统时间回拨时以当前时刻重置冷却，既不立即重试，也不等到错误的未来日期。
    const HRESULT hr = store.Set(updates::kLastCheckUtc, nowUtc);
    if (FAILED(hr))
        return Fail(hr);
    return last > nowUtc ? seconds(kCheckInterval) : seconds::zero();
}

Result<std::optional<AvailableUpdate>> CheckStable(ConfigStore& store, std::stop_token token) noexcept
try
{
    auto result = CheckGitHubRelease({GP_VERSION_MAJOR, GP_VERSION_MINOR, GP_VERSION_PATCH, GP_VERSION_BUILD}, token);
    if (result && !token.stop_requested())
    {
        const HRESULT hr = result.Value() ? store.Set(updates::kAvailableFor, std::wstring(GP_VERSION_WSTRING))
                                          : store.Reset(updates::kAvailableFor);
        if (FAILED(hr))
            GP_LOG_WARN("updater", "failed to save update hint: 0x{:08X}", static_cast<DWORD>(hr));
    }
    return result;
}
catch (...)
{
    return Fail(wil::ResultFromCaughtException());
}

bool HasUpdateHint(const ConfigStore& store) noexcept
{
    return store.Get(general::kCheckUpdates) && store.Get(updates::kAvailableFor) == GP_VERSION_WSTRING;
}

bool CanInstallUpdates() noexcept
{
    return !base::core::Trim(GP_UPDATE_PUBLISHER).empty();
}

HRESULT DownloadAndInstall(const AvailableUpdate& update, const ProgressCallback& progress,
                           std::stop_token token) noexcept
try
{
    UpdateService service(GP_UPDATE_PUBLISHER);
    const auto path = service.DownloadAndVerifyAsync(update, progress, token);
    if (!path)
        return path.Error();
    const HRESULT hr = service.LaunchInstaller(path.Value(), false, token);
    if (FAILED(hr))
        LOG_IF_WIN32_BOOL_FALSE(::DeleteFileW(path.Value().c_str()));
    return hr;
}
CATCH_RETURN()

UpdateSession::UpdateSession() : m_service(GP_UPDATE_PUBLISHER) {}

UpdateSession::~UpdateSession()
{
    if (!m_path.empty())
        (void)::DeleteFileW(m_path.c_str());
}

HRESULT UpdateSession::Download(const AvailableUpdate& update, const ProgressCallback& progress,
                                std::stop_token token) noexcept
{
    if (!m_path.empty())
        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    auto path = m_service.DownloadAndVerifyAsync(update, progress, token);
    if (!path)
        return path.Error();
    m_path = std::move(path.Value());
    return S_OK;
}

HRESULT UpdateSession::Install(std::stop_token token) noexcept
{
    if (m_path.empty())
        return E_ACCESSDENIED;
    const auto hr = m_service.LaunchInstaller(m_path, false, token);
    if (FAILED(hr))
        (void)::DeleteFileW(m_path.c_str());
    m_path.clear();
    return hr;
}

struct BackgroundChecks::Impl
{
    explicit Impl(ConfigStore& config) : store(config) {}

    ConfigStore& store;
    std::stop_source stop;
    std::mutex scheduling;
    wil::unique_threadpool_timer timer;

    void Schedule(seconds delay) noexcept
    {
        // 与析构互斥，保证停止后回调不能重新设置计时器。
        const std::lock_guard guard(scheduling);
        if (stop.stop_requested())
            return;
        LARGE_INTEGER relative{};
        relative.QuadPart = -delay.count() * 10'000'000LL;
        FILETIME due{relative.LowPart, static_cast<DWORD>(relative.HighPart)};
        ::SetThreadpoolTimer(timer.get(), &due, 0, 0);
    }

    static void CALLBACK OnTimer(PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER) noexcept
    {
        auto& self = *static_cast<Impl*>(context);
        if (self.stop.stop_requested())
            return;
        const auto now = duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
        const auto delay = ReserveBackgroundCheck(self.store, static_cast<uint32_t>(now));
        if (!delay)
        {
            GP_LOG_WARN("updater", "background check deferred: 0x{:08X}", static_cast<DWORD>(delay.Error()));
            self.Schedule(kCheckInterval);
            return;
        }
        if (delay.Value() != seconds::zero())
        {
            self.Schedule(delay.Value());
            return;
        }
        auto result = CheckStable(self.store, self.stop.get_token());
        if (!result && !self.stop.stop_requested())
            GP_LOG_WARN("updater", "background check failed: 0x{:08X}", static_cast<DWORD>(result.Error()));
        self.Schedule(kCheckInterval);
    }

    ~Impl()
    {
        {
            const std::lock_guard guard(scheduling);
            stop.request_stop();
        }
        timer.reset();
    }
};

BackgroundChecks::BackgroundChecks() noexcept = default;
BackgroundChecks::~BackgroundChecks() = default;

HRESULT BackgroundChecks::Start(ConfigStore& store) noexcept
try
{
    if (m_impl)
        return S_FALSE;
    auto impl = std::make_unique<Impl>(store);
    impl->timer.reset(::CreateThreadpoolTimer(Impl::OnTimer, impl.get(), nullptr));
    RETURN_LAST_ERROR_IF(!impl->timer);
    impl->Schedule(kStartupDelay);
    m_impl = std::move(impl);
    return S_OK;
}
CATCH_RETURN()
} // namespace gp::services::updater
