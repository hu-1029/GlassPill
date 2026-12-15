#include <gp/base/os/module.h>
#include <gp/contracts/ids/ids.h>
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
} // namespace

struct XamlHost::Impl
{
    explicit Impl(runtime::EngineThread& thread) : engine(thread) {}
    runtime::EngineThread& engine;
    std::shared_ptr<detail::TreeState> tree = std::make_shared<detail::TreeState>();
    std::shared_ptr<detail::TreeSession> session;
};

XamlHost::XamlHost(runtime::EngineThread& engine) : m_impl(std::make_unique<Impl>(engine)) {}

XamlHost::~XamlHost() noexcept
{
    Detach();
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
