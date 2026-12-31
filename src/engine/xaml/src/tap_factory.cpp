#include <gp/base/core/scope.h>
#include <gp/base/log/log.h>
#include <gp/engine/runtime/startup_timing.h>
#include <gp/engine/safety/guarded_call.h>
#include <gp/engine/xaml/tap_factory.h>

#include "property_writer.h"
#include "reinstall.h"
#include "resolve_element.h"
#include "tree_relay.h"
#include "tree_session.h"

#include <wil/result.h>
#include <winrt/base.h>

#include <atomic>
#include <memory>
#include <ocidl.h>
#include <roapi.h>
#include <thread>
#include <utility>
#include <xamlom.h>

namespace gp::engine::xaml::detail
{
struct Site
{
    winrt::com_ptr<IAgileReference> reference;
};

HRESULT ResolveElement(ElementHandle handle, ::IInspectable** result) noexcept
{
    RETURN_HR_IF(E_POINTER, !result);
    *result = nullptr;
    const auto session = CurrentSession();
    const auto site = session ? session->GetSite() : nullptr;
    RETURN_HR_IF(E_NOT_VALID_STATE, !site);
    return safety::GuardedCall("xaml.resolve", [&]() -> HRESULT {
        winrt::com_ptr<IXamlDiagnostics> diagnostics;
        RETURN_IF_FAILED(site->reference->Resolve(__uuidof(IXamlDiagnostics), diagnostics.put_void()));
        return diagnostics->GetIInspectableFromHandle(handle, result);
    });
}

namespace
{
HRESULT Listen(const std::shared_ptr<TreeSession>& session, IVisualTreeServiceCallback* callback)
{
    RETURN_IF_FAILED(::RoInitialize(RO_INIT_MULTITHREADED));
    GP_SCOPE_EXIT
    {
        ::RoUninitialize();
    };

    const auto site = session->GetSite();
    if (!site)
    {
        return S_FALSE;
    }
    winrt::com_ptr<IVisualTreeService3> service;
    RETURN_IF_FAILED(site->reference->Resolve(__uuidof(IVisualTreeService3), service.put_void()));
    if (session->Closed())
    {
        return S_FALSE;
    }
    // Advise 会同步回放已有树，不能在 SetSite 所在的 UI 线程执行，也不能持锁。
    runtime::MarkStartup(runtime::StartupEvent::AdviseBegin);
    winrt::com_ptr<ITreeRelay> relay;
    const bool reinstall = NeedsLocalReplay();
    const HRESULT adviseHr = SubscribeTree(
        callback, relay, [&](auto* observer) { return service->AdviseVisualTreeChange(observer); },
        [service](auto* observer) { return service->UnadviseVisualTreeChange(observer); },
        [site](InstanceHandle handle, ::IInspectable** target) -> HRESULT {
            winrt::com_ptr<IXamlDiagnostics> diagnostics;
            RETURN_IF_FAILED(site->reference->Resolve(__uuidof(IXamlDiagnostics), diagnostics.put_void()));
            return diagnostics->GetIInspectableFromHandle(handle, target);
        },
        std::chrono::seconds(30), reinstall);
    if (adviseHr == HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED) && reinstall)
    {
        // 卸载时已经撤销订阅，系统再枚举全桌面可能在其他 UI 线程上终止 Explorer。
        winrt::com_ptr<IXamlDiagnostics> diagnostics;
        const HRESULT resolve = site->reference->Resolve(__uuidof(IXamlDiagnostics), diagnostics.put_void());
        const HRESULT result = FAILED(resolve) ? resolve : ReplayCurrentRoots(session, diagnostics.get());
        GP_LOG_INFO("xaml", "reinstall without system enumeration: 0x{:08X}", static_cast<DWORD>(result));
        if (FAILED(result))
            session->MarkAdvised(result);
        session->WaitForClose();
        return S_OK;
    }
    runtime::MarkStartup(runtime::StartupEvent::AdviseEnd);
    GP_LOG_INFO("xaml", "visual tree subscription: hr=0x{:08X} reused={}", static_cast<DWORD>(adviseHr),
                adviseHr == S_FALSE);
    session->MarkAdvised(SUCCEEDED(adviseHr) ? S_OK : adviseHr);
    RETURN_IF_FAILED(adviseHr);
    // Detach 可以早于 Advise 返回。原子等待没有轮询，撤销始终在同一 MTA 且仅执行一次。
    session->WaitForClose();
    const HRESULT hr = session->ForUpgrade() ? relay->Suspend() : relay->Stop();
    GP_LOG_INFO("xaml", "visual tree {} completed: 0x{:08X}", session->ForUpgrade() ? "handoff" : "unsubscribe",
                static_cast<DWORD>(hr));
    return hr;
}

// MSVC 的原子弱引用要求双指针对齐。Tap 是进程内实现对象，尾部填充不参与 COM 接口布局。
#pragma warning(push)
#pragma warning(disable : 4324)
struct Tap : winrt::implements<Tap, IObjectWithSite, IVisualTreeServiceCallback2, IElementSink>
{
    Tap(const std::shared_ptr<TreeSession>& session, const std::shared_ptr<ExternalConnection>& connection)
        : m_session(session), m_connection(connection)
    {
    }

    HRESULT Connect(const std::shared_ptr<TreeSession>& session, const std::shared_ptr<Site>& binding)
    {
        {
            const std::lock_guard lock(m_mutex);
            if (m_revoked || session->Bind(binding) != S_OK)
            {
                return S_OK;
            }
            m_session.store(session);
            m_bound.store(true);
        }
        runtime::MarkStartup(runtime::StartupEvent::SiteBound);
        // 工作者持有 TAP 强引用直到 Unadvise 完成，TAP 仅弱引用会话，避免形成闭环。
        try
        {
            std::thread([session, tap = get_strong()]() noexcept {
                const HRESULT hr = safety::GuardedCall("xaml.listen", [&] {
                    return Listen(session, static_cast<IVisualTreeServiceCallback2*>(tap.get()));
                });
                if (FAILED(hr))
                {
                    GP_LOG_WARN("xaml", "Visual tree subscription failed: 0x{:08X}", static_cast<DWORD>(hr));
                }
                session->Close();
                session->ListenerExited(hr);
            }).detach();
        }
        catch (...)
        {
            session->Close();
            session->ListenerExited(S_OK);
            throw;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetSite(IUnknown* site) noexcept override
    {
        if (!site)
        {
            {
                const std::lock_guard lock(m_mutex);
                m_revoked = true;
            }
            if (const auto session = m_session.load().lock(); session && m_bound.exchange(false))
            {
                session->Close();
            }
            return S_OK;
        }
        const auto session = m_session.load().lock();
        const auto connection = m_connection.lock();
        if ((!session && !connection) || (session && session->Closed()))
        {
            return S_OK;
        }
        return safety::GuardedCall("xaml.set_site", [&]() -> HRESULT {
            winrt::com_ptr<IXamlDiagnostics> diagnostics;
            RETURN_IF_FAILED(site->QueryInterface(__uuidof(IXamlDiagnostics), diagnostics.put_void()));
            winrt::com_ptr<IVisualTreeService3> service;
            RETURN_IF_FAILED(diagnostics->QueryInterface(__uuidof(IVisualTreeService3), service.put_void()));

            auto binding = std::make_shared<Site>();
            RETURN_IF_FAILED(::RoGetAgileReference(AGILEREFERENCE_DEFAULT, __uuidof(IVisualTreeService3), service.get(),
                                                   binding->reference.put()));
            if (connection)
            {
                // 只跨线程传递敏捷引用。即便 SetSite 先到，也无需发起第二次诊断连接。
                const auto hr = connection->Subscribe(
                    [tap = get_strong(), binding](const auto& target) { return tap->Connect(target, binding); });
                return FAILED(hr) ? hr : S_OK;
            }
            return Connect(session, binding);
        });
    }

    HRESULT STDMETHODCALLTYPE GetSite(REFIID iid, void** result) noexcept override
    {
        RETURN_HR_IF(E_POINTER, !result);
        *result = nullptr;
        const auto session = m_session.load().lock();
        const auto binding = session && m_bound.load() ? session->GetSite() : nullptr;
        RETURN_HR_IF(E_FAIL, !binding);
        return safety::GuardedCall("xaml.get_site", [&] { return binding->reference->Resolve(iid, result); });
    }

    HRESULT STDMETHODCALLTYPE OnVisualTreeChange(ParentChildRelation relation, VisualElement element,
                                                 VisualMutationType mutation) noexcept override
    {
        return HandleChange(relation, element, mutation, nullptr);
    }

    HRESULT STDMETHODCALLTYPE OnAdd(ParentChildRelation relation, VisualElement element,
                                    ::IInspectable* target) noexcept override
    {
        return HandleChange(relation, element, VisualMutationType::Add, target);
    }

    HRESULT HandleChange(ParentChildRelation relation, VisualElement element, VisualMutationType mutation,
                         ::IInspectable* target) noexcept
    {
        const auto session = m_session.load().lock();
        if (!m_bound.load() || !session || session->Closed())
        {
            return S_OK;
        }

        return safety::GuardedCall("xaml.tree_change", [&]() -> HRESULT {
            // BSTR 借自诊断回调，切换线程前必须完成深拷贝并记录原始 UI 线程。
            ElementNode node;
            node.handle = element.Handle ? element.Handle : relation.Child;
            node.threadId = ::GetCurrentThreadId();
            if (mutation == VisualMutationType::Add)
            {
                runtime::MarkStartup(runtime::StartupEvent::FirstAdd);
                node.parent = relation.Parent;
                if (element.Type)
                {
                    node.type.assign(element.Type, ::SysStringLen(element.Type));
                }
                if (element.Name)
                {
                    node.name.assign(element.Name, ::SysStringLen(element.Name));
                }
                if (!node.parent && target && node.type == L"Windows.UI.Xaml.Hosting.DesktopWindowXamlSource")
                {
                    RememberIsland(target);
                }
                CaptureElementContext(node, target);
                const auto index = node.parent ? std::optional<uint32_t>(relation.ChildIndex) : std::nullopt;
                RETURN_IF_FAILED(session->Post(TreeChange::Kind::Add, std::move(node), index));
            }
            else if (mutation == VisualMutationType::Remove)
            {
                RETURN_IF_FAILED(session->Post(TreeChange::Kind::Remove, std::move(node), {}));
            }
            return S_OK;
        });
    }

    HRESULT STDMETHODCALLTYPE OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) noexcept override
    {
        return S_OK;
    }

  private:
    std::atomic<std::weak_ptr<TreeSession>> m_session;
    std::weak_ptr<ExternalConnection> m_connection;
    std::mutex m_mutex;
    bool m_revoked = false;
    std::atomic<bool> m_bound{false};
};
#pragma warning(pop)
static_assert(alignof(Tap) >= alignof(std::atomic<std::weak_ptr<TreeSession>>));

struct TapFactory : winrt::implements<TapFactory, IClassFactory>
{
    explicit TapFactory(std::shared_ptr<ExternalConnection> connection) : m_connection(std::move(connection)) {}
    std::shared_ptr<ExternalConnection> m_connection;

    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** result) noexcept override
    {
        RETURN_HR_IF(E_POINTER, !result);
        *result = nullptr;
        RETURN_HR_IF(CLASS_E_NOAGGREGATION, outer != nullptr);
        return safety::GuardedCall("xaml.create_tap", [&] {
            auto tap = winrt::make_self<Tap>(m_connection ? nullptr : CurrentSession(), m_connection);
            return static_cast<IObjectWithSite*>(tap.get())->QueryInterface(iid, result);
        });
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) noexcept override
    {
        if (lock)
        {
            ++winrt::get_module_lock();
        }
        else
        {
            --winrt::get_module_lock();
        }
        return S_OK;
    }
};
} // namespace
} // namespace gp::engine::xaml::detail

namespace gp::engine::xaml
{
HRESULT CreateTapClassFactory(REFIID iid, void** result, const std::shared_ptr<ExternalConnection>& connection) noexcept
{
    RETURN_HR_IF(E_POINTER, !result);
    *result = nullptr;
    return safety::GuardedCall("xaml.factory", [&] {
        auto factory = winrt::make_self<detail::TapFactory>(connection);
        return static_cast<IClassFactory*>(factory.get())->QueryInterface(iid, result);
    });
}
} // namespace gp::engine::xaml
