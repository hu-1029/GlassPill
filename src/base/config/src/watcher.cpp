#include <gp/base/config/watcher.h>
#include <gp/base/core/error.h>
#include <gp/base/os/registry.h>

#include <wil/resource.h>

#include <mutex>
#include <utility>

namespace gp::base::config
{

struct ConfigWatcher::Impl
{
    gp::base::os::RegKey key;
    wil::unique_handle notifyEvent;
    PTP_WAIT tpWait = nullptr;
    PTP_TIMER tpTimer = nullptr;
    std::function<void()> onChanged;
    uint32_t coalesceMs = 50U;

    std::mutex mutex;
    bool stopping = false;
    bool timerArmed = false;

    HRESULT ArmNotifyLocked() noexcept
    {
        if (!key.IsValid() || !notifyEvent.is_valid() || tpWait == nullptr)
        {
            return E_UNEXPECTED;
        }

        if (::ResetEvent(notifyEvent.get()) == FALSE)
        {
            return gp::base::core::HResultFromLastError();
        }

        ::SetThreadpoolWait(tpWait, notifyEvent.get(), nullptr);

        constexpr DWORD kNotifyFilter = REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET;
        const LSTATUS status = ::RegNotifyChangeKeyValue(key.Get(), TRUE, kNotifyFilter, notifyEvent.get(), TRUE);
        if (status != ERROR_SUCCESS)
        {
            ::SetThreadpoolWait(tpWait, nullptr, nullptr);
            return HRESULT_FROM_WIN32(status);
        }
        return S_OK;
    }

    void ArmTimerLocked() noexcept
    {
        if (tpTimer == nullptr || timerArmed)
        {
            return;
        }

        const int64_t relative100ns = (coalesceMs == 0U) ? -1LL : (-static_cast<int64_t>(coalesceMs) * 10000LL);
        FILETIME dueTime = {};
        dueTime.dwLowDateTime = static_cast<DWORD>(static_cast<uint64_t>(relative100ns) & 0xFFFFFFFFULL);
        dueTime.dwHighDateTime = static_cast<DWORD>(static_cast<uint64_t>(relative100ns) >> 32U);
        ::SetThreadpoolTimer(tpTimer, &dueTime, 0U, 0U);
        timerArmed = true;
    }

    static void CALLBACK OnRegistrySignaled(PTP_CALLBACK_INSTANCE, PVOID context, PTP_WAIT, TP_WAIT_RESULT) noexcept
    {
        auto* self = static_cast<Impl*>(context);
        if (self == nullptr)
        {
            return;
        }

        const std::lock_guard<std::mutex> lock(self->mutex);
        if (self->stopping)
        {
            return;
        }

        (void)self->ArmNotifyLocked();
        self->ArmTimerLocked();
    }

    static void CALLBACK OnCoalesceTimer(PTP_CALLBACK_INSTANCE, PVOID context, PTP_TIMER) noexcept
    {
        auto* self = static_cast<Impl*>(context);
        if (self == nullptr)
        {
            return;
        }

        {
            const std::lock_guard<std::mutex> lock(self->mutex);
            self->timerArmed = false;
            if (self->stopping)
            {
                return;
            }
        }

        try
        {
            if (self->onChanged)
            {
                self->onChanged();
            }
        }
        catch (...)
        {
        }
    }

    void Shutdown() noexcept
    {
        {
            const std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
            timerArmed = false;
        }

        // 先停止并等待注册表等待回调结束，确保不会再重新调度合并定时器
        if (tpWait != nullptr)
        {
            ::SetThreadpoolWait(tpWait, nullptr, nullptr);
            ::WaitForThreadpoolWaitCallbacks(tpWait, TRUE);
            ::CloseThreadpoolWait(tpWait);
            tpWait = nullptr;
        }

        // 再停止并等待合并定时器及其中正在执行的 onChanged 回调完全返回
        if (tpTimer != nullptr)
        {
            ::SetThreadpoolTimer(tpTimer, nullptr, 0U, 0U);
            ::WaitForThreadpoolTimerCallbacks(tpTimer, TRUE);
            ::CloseThreadpoolTimer(tpTimer);
            tpTimer = nullptr;
        }

        key.Close();
        notifyEvent.reset();
    }
};

ConfigWatcher::ConfigWatcher() noexcept = default;

ConfigWatcher::~ConfigWatcher() noexcept
{
    Stop();
}

HRESULT ConfigWatcher::Start(HKEY root, std::wstring rootPath, std::function<void()> onChanged,
                             uint32_t coalesceMs) noexcept
{
    Stop();

    if (root == nullptr || !onChanged)
    {
        return E_INVALIDARG;
    }

    try
    {
        auto keyRes = gp::base::os::RegKey::Open(root, rootPath, KEY_NOTIFY);
        if (keyRes.Failed() && keyRes.Error() == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
        {
            keyRes = gp::base::os::RegKey::Create(root, rootPath, KEY_NOTIFY);
        }
        if (keyRes.Failed())
        {
            return keyRes.Error();
        }

        auto impl = std::make_unique<Impl>();
        impl->key = std::move(keyRes).Value();
        impl->onChanged = std::move(onChanged);
        impl->coalesceMs = coalesceMs;

        impl->notifyEvent.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!impl->notifyEvent.is_valid())
        {
            return gp::base::core::HResultFromLastError();
        }

        impl->tpTimer = ::CreateThreadpoolTimer(&Impl::OnCoalesceTimer, impl.get(), nullptr);
        if (impl->tpTimer == nullptr)
        {
            const HRESULT hr = gp::base::core::HResultFromLastError();
            impl->Shutdown();
            return hr;
        }

        impl->tpWait = ::CreateThreadpoolWait(&Impl::OnRegistrySignaled, impl.get(), nullptr);
        if (impl->tpWait == nullptr)
        {
            const HRESULT hr = gp::base::core::HResultFromLastError();
            impl->Shutdown();
            return hr;
        }

        HRESULT armHr = S_OK;
        {
            const std::lock_guard<std::mutex> lock(impl->mutex);
            armHr = impl->ArmNotifyLocked();
        }
        if (FAILED(armHr))
        {
            impl->Shutdown();
            return armHr;
        }

        m_impl = std::move(impl);
        return S_OK;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

void ConfigWatcher::Stop() noexcept
{
    if (m_impl)
    {
        m_impl->Shutdown();
        m_impl.reset();
    }
}

bool ConfigWatcher::IsRunning() const noexcept
{
    return m_impl != nullptr;
}

} // namespace gp::base::config
