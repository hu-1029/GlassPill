#include <gp/engine/runtime/startup_timing.h>
#include <gp/engine/safety/guarded_call.h>

#include "loader.h"

#include <winrt/base.h>

#include <docobj.h>
#include <shlguid.h>

namespace gp::apps::loader
{
namespace
{
// Shell 服务命令组复用 OLE 的命令编号，SDK 未单独命名 SSOCMDID_OPEN / SSOCMDID_CLOSE。
constexpr DWORD kSsoOpen = OLECMDID_NEW;
constexpr DWORD kSsoClose = OLECMDID_SAVE;

struct ShellServiceObject : winrt::implements<ShellServiceObject, IOleCommandTarget>
{
    HRESULT STDMETHODCALLTYPE QueryStatus(const GUID*, ULONG, OLECMD[], OLECMDTEXT*) noexcept override
    {
        return engine::safety::GuardedCall("loader.query_status", [] { return E_NOTIMPL; });
    }

    HRESULT STDMETHODCALLTYPE Exec(const GUID* group, DWORD command, DWORD, VARIANT*, VARIANT*) noexcept override
    {
        return engine::safety::GuardedCall("loader.exec", [&]() -> HRESULT {
            engine::runtime::MarkStartup(engine::runtime::StartupEvent::SsoExec);
            if (!group || *group != CGID_ShellServiceObject)
            {
                return OLECMDERR_E_UNKNOWNGROUP;
            }
            switch (command)
            {
            case kSsoOpen:
                engine::runtime::MarkStartup(engine::runtime::StartupEvent::SsoOpen);
                StartFromShellService();
                return S_OK;
            case kSsoClose:
                Shutdown();
                return S_OK;
            default:
                return OLECMDERR_E_NOTSUPPORTED;
            }
        });
    }
};
} // namespace

HRESULT CreateShellService(REFIID iid, void** result)
{
    auto object = winrt::make_self<ShellServiceObject>();
    return static_cast<IOleCommandTarget*>(object.get())->QueryInterface(iid, result);
}
} // namespace gp::apps::loader
