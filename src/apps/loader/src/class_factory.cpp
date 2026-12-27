#include <gp/base/os/module.h>
#include <gp/contracts/ids/ids.h>
#include <gp/engine/runtime/runtime.h>
#include <gp/engine/runtime/startup_timing.h>
#include <gp/engine/safety/guarded_call.h>
#include <gp/engine/xaml/tap_factory.h>
#include <gp/services/registration/registration.h>

#include "loader.h"

#include <winrt/base.h>

#include <objbase.h>

namespace gp::apps::loader
{
namespace
{
struct ShellServiceFactory : winrt::implements<ShellServiceFactory, IClassFactory>
{
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** result) noexcept override
    {
        return engine::safety::GuardedCall("loader.create_sso", [&]() -> HRESULT {
            engine::runtime::MarkStartup(engine::runtime::StartupEvent::SsoCreate);
            if (!result)
            {
                return E_POINTER;
            }
            *result = nullptr;
            return outer ? CLASS_E_NOAGGREGATION : CreateShellService(iid, result);
        });
    }

    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) noexcept override
    {
        return engine::safety::GuardedCall("loader.lock", [lock] {
            if (lock)
            {
                ++winrt::get_module_lock();
            }
            else
            {
                --winrt::get_module_lock();
            }
        });
    }
};
} // namespace
} // namespace gp::apps::loader

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** result)
{
    using namespace gp::apps::loader;
    return gp::engine::safety::GuardedCall("loader.factory", [&]() -> HRESULT {
        if (!result)
        {
            return E_POINTER;
        }
        *result = nullptr;
        if (clsid == gp::contracts::ids::CLSID_GlassLoaderShellService)
        {
            gp::engine::runtime::MarkStartup(gp::engine::runtime::StartupEvent::SsoFactory);
            auto factory = winrt::make_self<ShellServiceFactory>();
            return static_cast<IClassFactory*>(factory.get())->QueryInterface(iid, result);
        }
        if (clsid == gp::contracts::ids::CLSID_GlassXamlTap)
        {
            // SSO 已经启动时，进程内发起的连接沿用已发布会话。外部工厂独享一次交接。
            const auto connection = CanStartFromInjection() ? gp::engine::xaml::MakeExternalConnection() : nullptr;
            const HRESULT hr = gp::engine::xaml::CreateTapClassFactory(iid, result, connection);
            if (SUCCEEDED(hr) && connection)
            {
                // 启动失败不影响已交付的工厂。没有会话时 TAP 自动空转。
                (void)gp::engine::safety::GuardedCall("loader.injected", [&] { StartFromInjection(connection); });
            }
            return hr;
        }
        return CLASS_E_CLASSNOTAVAILABLE;
    });
}

STDAPI DllCanUnloadNow()
{
    using namespace gp::engine::runtime;
    const HRESULT hr = gp::engine::safety::GuardedCall("loader.can_unload", [] {
        // SSO、TAP、两个工厂和显式 LockServer 共用同一 DLL 的模块锁。
        return !gp::apps::loader::IsResident() && !winrt::get_module_lock() &&
                       Runtime::Instance().Status() == EngineStatus::NotLoaded
                   ? S_OK
                   : S_FALSE;
    });
    return hr == S_OK ? S_OK : S_FALSE;
}

// 注册与反注册仅由 regsvr32 或安装程序调用，常规 explorer 加载路径不会触达注册服务。
STDAPI DllRegisterServer()
{
    return gp::engine::safety::GuardedCall("loader.register", []() -> HRESULT {
        const HMODULE module =
            gp::apps::loader::g_module ? gp::apps::loader::g_module : gp::base::os::GetCurrentModule();
        const auto pathRes = gp::base::os::GetModulePath(module);
        if (pathRes.Failed())
        {
            return pathRes.Error();
        }
        return gp::services::registration::RegisterLoader(pathRes.Value());
    });
}

STDAPI DllUnregisterServer()
{
    using gp::services::registration::UnregisterLoader;
    return gp::engine::safety::GuardedCall("loader.unregister", [] { return UnregisterLoader(); });
}
