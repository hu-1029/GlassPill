#include <gp/base/core/error.h>
#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/contracts/ids/ids.h>
#include <gp/engine/runtime/dll_notification.h>
#include <gp/engine/runtime/startup_timing.h>
#include <gp/engine/safety/guarded_call.h>
#include <gp/engine/xaml/xaml_host.h>

#include "../rules/early_attach.h"
#include "early_attach.h"
#include "tree_session.h"

#include <wil/resource.h>
#include <wil/result.h>

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <xamlom.h>

namespace gp::engine::xaml
{
namespace
{
// 加载器锁内只比较固定的 ASCII 模块名并投递预建工作项。线程池不持有宿主，也不等待 STA。
struct AttachRetry
{
    runtime::EngineThread& engine;
    std::shared_ptr<std::function<void()>> retry;
    XamlHost::Subscription taskbar;
    runtime::DllLoadNotification modules;
    PTP_WORK work = nullptr;
    hook::HookRegistry* hooks = nullptr;
    std::shared_ptr<detail::EarlyAttach> early;
    runtime::EngineThread::TimerId timer = 0;

    AttachRetry(runtime::EngineThread& thread, std::function<void()> callback)
        : engine(thread), retry(std::make_shared<std::function<void()>>(std::move(callback)))
    {
    }

    ~AttachRetry() noexcept
    {
        if (early)
        {
            early->Stop();
        }
        if (timer)
        {
            (void)engine.Cancel(timer);
        }
        modules.Unregister();
        if (work)
        {
            ::WaitForThreadpoolWorkCallbacks(work, TRUE);
            ::CloseThreadpoolWork(work);
        }
    }

    static void Loaded(void* context, std::wstring_view name, std::wstring_view) noexcept
    {
        constexpr std::wstring_view expected = rules::kXamlModule;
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

// 两条路径共用一次性请求。模块查询、路径和连接名分配都在激活钩子之外完成。
struct XamlHost::AttachRequest
{
    std::shared_ptr<detail::TreeSession> session;
    decltype(&::InitializeXamlDiagnosticsEx) initialize;
    DWORD pid = ::GetCurrentProcessId();
    std::wstring path;

    AttachRequest(std::shared_ptr<detail::TreeSession> connection, HMODULE xaml)
        : session(std::move(connection)),
          initialize(reinterpret_cast<decltype(initialize)>(::GetProcAddress(xaml, "InitializeXamlDiagnosticsEx")))
    {
        THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND), !initialize);
        auto module = base::os::GetModulePath(base::os::GetCurrentModule());
        THROW_IF_FAILED(module.Error());
        path = std::move(module).Value();
    }
};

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

HRESULT XamlHost::AttachWhenReady(const SubscribeTaskbar& subscribe, hook::HookRegistry* earlyHooks) noexcept
try
{
    RETURN_HR_IF(RPC_E_WRONG_THREAD, !m_impl->engine.IsCurrentThread());
    if (m_impl->pending || (m_impl->session && !m_impl->session->Closed()))
    {
        return S_FALSE;
    }
    // 先订阅再检查，避免在检查模块与安装通知之间漏掉唯一一次加载。
    auto pending = std::make_unique<AttachRetry>(m_impl->engine, [this] {
        if (!m_impl->pending)
        {
            return;
        }
        const HRESULT hr = Retry();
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
    pending->hooks = SUCCEEDED(watch) ? earlyHooks : nullptr;
    m_impl->pending = std::move(pending);
    return Retry();
}
CATCH_RETURN()

HRESULT XamlHost::Retry(bool expired) noexcept
{
    auto& pending = *m_impl->pending;
    if (!pending.hooks)
    {
        return Attach();
    }

    using detail::EarlyAttach;
    const auto result = safety::GuardedCall("xaml.early.retry", [&]() -> HRESULT {
        if (pending.early)
        {
            return pending.early->Poll(expired);
        }
        wil::unique_hmodule module;
        if (!::GetModuleHandleExW(0, rules::kXamlModule, module.put()))
        {
            return E_NOT_VALID_STATE;
        }

        // 在 STA 预建会话。回调只持有会话和模块，不借用宿主，排空超时也不会访问已析构的宿主。
        auto session = std::make_shared<detail::TreeSession>(m_impl->engine, m_impl->tree, true);
        pending.early = std::make_shared<EarlyAttach>(
            [hooks = pending.hooks](const hook::IatHookSpec& spec) {
                const hook::HookDefinition group[]{spec};
                return hooks->InstallGroup(EarlyAttach::kGroup, group);
            },
            [hooks = pending.hooks] { return hooks->UninstallGroup(EarlyAttach::kGroup); },
            [request = AttachRequest(session, module.get())] {
                const auto hr = Attach(request);
                if (SUCCEEDED(hr))
                {
                    runtime::MarkStartup(runtime::StartupEvent::HookAttach);
                }
                return hr;
            },
            [work = pending.work] { ::SubmitThreadpoolWork(work); });
        m_impl->session = std::move(session);
        pending.timer = pending.engine.PostDelayed(
            [this, weak = std::weak_ptr(pending.retry)] {
                if (const auto token = weak.lock(); token && m_impl->pending && m_impl->pending->retry == token)
                {
                    (void)Retry(true);
                }
            },
            rules::kActivationTimeoutMs);
        RETURN_HR_IF(E_FAIL, !pending.timer);
        return pending.early->OnModule(std::move(module));
    });
    if (result == E_PENDING || (result == E_NOT_VALID_STATE && !pending.early))
    {
        return E_NOT_VALID_STATE;
    }
    if (result == S_OK && !m_impl->session->Closed())
    {
        runtime::FlushStartupTiming();
        m_impl->pending.reset();
        return S_OK;
    }
    GP_LOG_WARN("xaml", "early attach unavailable, reverting to normal attach: 0x{:08X}", static_cast<DWORD>(result));
    pending.hooks = nullptr;
    if (pending.early)
    {
        pending.early->Stop();
        pending.early.reset();
        m_impl->session->Close();
    }
    return Attach();
}

HRESULT XamlHost::Attach() noexcept
try
{
    if (m_impl->session && !m_impl->session->Closed())
    {
        return S_FALSE;
    }

    // 只借用已加载的 XAML，临时引用覆盖初始化调用，不主动改变 Explorer 的加载时机。
    wil::unique_hmodule xaml;
    if (!::GetModuleHandleExW(0, rules::kXamlModule, xaml.put()))
    {
        return E_NOT_VALID_STATE;
    }
    // 普通挂入也可能赶上首次 Add。在所属 UI 线程完成预写，避免绕经引擎 STA 再排队回 UI。
    const AttachRequest request(std::make_shared<detail::TreeSession>(m_impl->engine, m_impl->tree, true), xaml.get());
    m_impl->session = request.session;
    const HRESULT hr = Attach(request);
    if (FAILED(hr))
    {
        m_impl->session->Close();
    }
    else
    {
        runtime::MarkStartup(runtime::StartupEvent::Attach);
        m_impl->pending.reset();
    }
    return hr;
}
CATCH_RETURN()

HRESULT XamlHost::Attach(const AttachRequest& request) noexcept
{
    // 初始化可能同步触发类工厂。发布会话后再调用系统，期间不能持有任何宿主锁。
    RETURN_HR_IF(E_ABORT, request.session->Closed());
    RETURN_IF_FAILED(detail::PublishSession(request.session));
    return safety::GuardedCall("xaml.attach", [&] {
        // 与实机采集工具使用同一组目标端点；进程内不等待、不重试其他错误。
        HRESULT hr = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        for (const auto* endpoint : {L"VisualDiagConnection1", L"VisualDiagConnection2", L"VisualDiagConnection3"})
        {
            hr = request.initialize(endpoint, request.pid, L"", request.path.c_str(),
                                    contracts::ids::CLSID_GlassXamlTap, nullptr);
            if (hr != HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
            {
                break;
            }
        }
        return hr;
    });
}

HRESULT XamlHost::AttachExternal(const std::shared_ptr<ExternalConnection>& connection) noexcept
try
{
    if (m_impl->session && !m_impl->session->Closed())
    {
        return S_FALSE;
    }

    auto session = std::make_shared<detail::TreeSession>(m_impl->engine, m_impl->tree, false, connection != nullptr);
    RETURN_IF_FAILED(detail::PublishSession(session));
    m_impl->session = std::move(session);
    m_impl->pending.reset();
    if (connection)
    {
        runtime::MarkStartup(runtime::StartupEvent::Attach);
        return connection->Publish(m_impl->session);
    }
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
        session->TrackListener();
    }
    else
    {
        m_impl->tree->mirror.Clear();
    }
}

detail::TreeState& XamlHost::State() noexcept
{
    return *m_impl->tree;
}

runtime::EngineThread& XamlHost::Engine() noexcept
{
    return m_impl->engine;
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
