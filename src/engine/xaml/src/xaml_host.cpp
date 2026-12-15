#include <gp/base/core/error.h>
#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/contracts/ids/ids.h>
#include <gp/engine/runtime/dll_notification.h>
#include <gp/engine/safety/guarded_call.h>
#include <gp/engine/xaml/xaml_host.h>

#include "tree_session.h"

#include <wil/resource.h>
#include <wil/result.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <utility>
#include <xamlom.h>

namespace gp::engine::xaml
{
namespace
{
std::atomic<uint64_t> g_nextConnection{1};

// 加载器锁内只比较固定的 ASCII 模块名并投递预建工作项。线程池不持有宿主，也不等待 STA。
struct AttachRetry
{
    runtime::EngineThread& engine;
    std::shared_ptr<std::function<void()>> retry;
    XamlHost::Subscription taskbar;
    runtime::DllLoadNotification modules;
    PTP_WORK work = nullptr;

    AttachRetry(runtime::EngineThread& thread, std::function<void()> callback)
        : engine(thread), retry(std::make_shared<std::function<void()>>(std::move(callback)))
    {
    }

    ~AttachRetry() noexcept
    {
        modules.Unregister();
        if (work)
        {
            ::WaitForThreadpoolWorkCallbacks(work, TRUE);
            ::CloseThreadpoolWork(work);
        }
    }

    static void Loaded(void* context, std::wstring_view name, std::wstring_view) noexcept
    {
        constexpr std::wstring_view expected = L"windows.ui.xaml.dll";
        if (name.size() != expected.size())
        {
            return;
        }
        for (size_t i = 0; i < name.size(); ++i)
        {
            const auto ch = name[i];
            if ((ch >= L'A' && ch <= L'Z' ? ch + (L'a' - L'A') : ch) != expected[i])
            {
                return;
            }
        }
        ::SubmitThreadpoolWork(static_cast<AttachRetry*>(context)->work);
    }

    auto WeakRetry() const noexcept
    {
        return [weak = std::weak_ptr(retry)] {
            if (const auto callback = weak.lock())
            {
                (*callback)();
            }
        };
    }

    static void CALLBACK Dispatch(PTP_CALLBACK_INSTANCE, void* context, PTP_WORK) noexcept
    {
        auto& self = *static_cast<AttachRetry*>(context);
        (void)safety::GuardedCall("xaml.retry.post", [&] { return self.engine.Post(self.WeakRetry()); });
    }

    HRESULT Watch() noexcept
    {
        work = ::CreateThreadpoolWork(Dispatch, this, nullptr);
        return work ? modules.Register(Loaded, this) : base::core::HResultFromLastError();
    }
};
} // namespace

struct XamlHost::Impl
{
    explicit Impl(runtime::EngineThread& thread) : engine(thread) {}
    runtime::EngineThread& engine;
    std::shared_ptr<detail::TreeState> tree = std::make_shared<detail::TreeState>();
    std::shared_ptr<detail::TreeSession> session;
    std::unique_ptr<AttachRetry> pending;
};

XamlHost::XamlHost(runtime::EngineThread& engine) : m_impl(std::make_unique<Impl>(engine)) {}

XamlHost::~XamlHost() noexcept
{
    Detach();
}

HRESULT XamlHost::AttachWhenReady(const SubscribeTaskbar& subscribe) noexcept
try
{
    RETURN_HR_IF(RPC_E_WRONG_THREAD, !m_impl->engine.IsCurrentThread());
    if (m_impl->pending || (m_impl->session && !m_impl->session->Closed()))
    {
        return S_FALSE;
    }
    // 先订阅再检查，避免在检查模块与安装通知之间漏掉唯一一次加载。
    auto pending = std::make_unique<AttachRetry>(m_impl->engine, [this] {
        const HRESULT hr = Attach();
        if (FAILED(hr) && hr != E_NOT_VALID_STATE)
        {
            GP_LOG_WARN("xaml", "attach retry failed: 0x{:08X}", static_cast<DWORD>(hr));
        }
    });
    if (subscribe)
    {
        pending->taskbar = subscribe(pending->WeakRetry());
    }
    const HRESULT watch = pending->Watch();
    if (FAILED(watch) || !pending->taskbar)
    {
        GP_LOG_WARN("xaml", "limited attach notifications: module=0x{:08X} taskbar={}", static_cast<DWORD>(watch),
                    static_cast<bool>(pending->taskbar));
    }
    m_impl->pending = std::move(pending);
    return Attach();
}
CATCH_RETURN()

HRESULT XamlHost::Attach() noexcept
try
{
    if (m_impl->session && !m_impl->session->Closed())
    {
        return S_FALSE;
    }

    // 只借用已加载的 XAML，临时引用覆盖初始化调用，不主动改变 Explorer 的加载时机。
    wil::unique_hmodule xaml;
    if (!::GetModuleHandleExW(0, L"Windows.UI.Xaml.dll", xaml.put()))
    {
        return E_NOT_VALID_STATE;
    }
    const auto initialize = reinterpret_cast<decltype(&::InitializeXamlDiagnosticsEx)>(
        ::GetProcAddress(xaml.get(), "InitializeXamlDiagnosticsEx"));
    RETURN_HR_IF(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND), !initialize);

    const auto path = base::os::GetModulePath(base::os::GetCurrentModule());
    RETURN_IF_FAILED(path.Error());
    const DWORD pid = ::GetCurrentProcessId();
    const auto name = L"GlassPill.Tap." + std::to_wstring(pid) + L"." + std::to_wstring(g_nextConnection.fetch_add(1));
    auto session = std::make_shared<detail::TreeSession>(m_impl->engine, m_impl->tree);
    // 初始化可能同步触发类工厂。发布会话后再调用系统，期间不能持有任何宿主锁。
    RETURN_IF_FAILED(detail::PublishSession(session));
    m_impl->session = session;
    const HRESULT hr = safety::GuardedCall("xaml.attach", [&] {
        return initialize(name.c_str(), pid, L"", path.Value().c_str(), contracts::ids::CLSID_GlassXamlTap, nullptr);
    });
    if (FAILED(hr))
    {
        session->Close();
    }
    else
    {
        m_impl->pending.reset();
    }
    return hr;
}
CATCH_RETURN()

HRESULT XamlHost::AttachExternal() noexcept
try
{
    if (m_impl->session && !m_impl->session->Closed())
    {
        return S_FALSE;
    }

    auto session = std::make_shared<detail::TreeSession>(m_impl->engine, m_impl->tree);
    RETURN_IF_FAILED(detail::PublishSession(session));
    m_impl->session = std::move(session);
    m_impl->pending.reset();
    return S_OK;
}
CATCH_RETURN()

HRESULT XamlHost::WaitUntilReady(DWORD timeoutMs) const noexcept
{
    const auto session = m_impl->session;
    if (!session)
    {
        return E_NOT_VALID_STATE;
    }

    const ULONGLONG start = ::GetTickCount64();
    RETURN_IF_FAILED(session->WaitForAdvised(timeoutMs));

    DWORD remaining = timeoutMs;
    if (timeoutMs != INFINITE)
    {
        const ULONGLONG elapsed = ::GetTickCount64() - start;
        remaining = elapsed >= timeoutMs ? 0U : static_cast<DWORD>(timeoutMs - elapsed);
    }
    return m_impl->engine.InvokeSync([] {}, remaining);
}

void XamlHost::Detach() noexcept
{
    m_impl->pending.reset();
    if (auto session = std::exchange(m_impl->session, {}))
    {
        session->Close();
    }
    else
    {
        m_impl->tree->mirror.Clear();
    }
}

ElementMirror& XamlHost::Mirror() noexcept
{
    return m_impl->tree->mirror;
}

XamlHost::Subscription XamlHost::Subscribe(Callback callback) noexcept
try
{
    if (!callback)
    {
        return {};
    }
    auto listener = std::make_shared<Callback>(std::move(callback));
    const std::lock_guard guard(m_impl->tree->mutex);
    auto& subscribers = m_impl->tree->subscribers;
    std::erase_if(subscribers, [](const auto& entry) { return entry.expired(); });
    subscribers.emplace_back(listener);
    return listener;
}
catch (...)
{
    return {};
}
} // namespace gp::engine::xaml
