#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/module.h>
#include <gp/base/os/process.h>
#include <gp/base/os/registry.h>
#include <gp/contracts/ids/ids.h>
#include <gp/services/registration/registration.h>

#include <gtest/gtest.h>
#include <wil/com.h>
#include <wil/resource.h>

#include <docobj.h>
#include <format>
#include <objbase.h>
#include <ocidl.h>
#include <shlguid.h>
#include <string>

namespace
{
using gp::contracts::ids::CLSID_GlassLoaderShellService;
using gp::contracts::ids::CLSID_GlassXamlTap;

class LoaderDll : public testing::Test
{
  protected:
    using Entry = HRESULT(STDAPICALLTYPE*)();
    using FactoryEntry = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);

    void SetUp() override
    {
        constexpr DWORD flags = LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32;
        m_module.reset(::LoadLibraryExW(gp::contracts::ids::kLoaderDllName, nullptr, flags));
        ASSERT_TRUE(m_module);
        m_factory = reinterpret_cast<FactoryEntry>(::GetProcAddress(m_module.get(), "DllGetClassObject"));
        m_canUnload = reinterpret_cast<Entry>(::GetProcAddress(m_module.get(), "DllCanUnloadNow"));
        ASSERT_NE(nullptr, m_factory);
        ASSERT_NE(nullptr, m_canUnload);
        ASSERT_EQ(S_OK, m_canUnload());
    }

    wil::unique_hmodule m_module;
    FactoryEntry m_factory = nullptr;
    Entry m_canUnload = nullptr;
};

TEST_F(LoaderDll, UnknownClassesAndInvalidFactoryArgsFail)
{
    void* result = this;
    EXPECT_EQ(CLASS_E_CLASSNOTAVAILABLE, m_factory(GUID_NULL, __uuidof(IClassFactory), &result));
    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(E_POINTER, m_factory(CLSID_GlassLoaderShellService, __uuidof(IClassFactory), nullptr));
    EXPECT_EQ(E_NOINTERFACE, m_factory(CLSID_GlassLoaderShellService, __uuidof(IOleCommandTarget), &result));
    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(S_OK, m_canUnload());
}

TEST_F(LoaderDll, RegisterAndUnregisterDelegateToRegistrationService)
{
    using gp::base::core::MakeScopeExit;
    using gp::base::os::RegKey;
    using gp::base::os::RegView;
    using gp::services::registration::QueryRegistration;
    using gp::services::registration::RegistryRoot;

    const auto registerServer = reinterpret_cast<Entry>(::GetProcAddress(m_module.get(), "DllRegisterServer"));
    const auto unregisterServer = reinterpret_cast<Entry>(::GetProcAddress(m_module.get(), "DllUnregisterServer"));
    ASSERT_NE(nullptr, registerServer);
    ASSERT_NE(nullptr, unregisterServer);

    const auto modulePathRes = gp::base::os::GetModulePath(m_module.get());
    ASSERT_TRUE(modulePathRes.Ok());

    GUID guid = {};
    ASSERT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    const std::wstring guidName = gp::base::core::FormatGuid(guid);
    ASSERT_FALSE(guidName.empty());

    constexpr wchar_t kTestParentPath[] = L"Software\\GlassPill.Test";
    const std::wstring testRootPath = std::wstring(kTestParentPath) + L"\\" + guidName;
    const auto cleanupGuard = MakeScopeExit([&]() noexcept {
        constexpr REGSAM kCleanupAccess = KEY_READ | KEY_WRITE | DELETE;
        if (auto parent = RegKey::Open(HKEY_CURRENT_USER, kTestParentPath, kCleanupAccess, RegView::Force64);
            parent.Ok())
        {
            (void)parent.Value().DeleteSubTree(guidName);
        }
    });

    auto testKeyRes = RegKey::Create(HKEY_CURRENT_USER, testRootPath, KEY_ALL_ACCESS, RegView::Force64);
    ASSERT_TRUE(testKeyRes.Ok());

    const auto elevatedRes = gp::base::os::IsProcessElevated(::GetCurrentProcess());
    ASSERT_TRUE(elevatedRes.Ok());

    // 将进程内 HKEY_LOCAL_MACHINE 临时重定向到 HKCU 测试根，验证真实导出且绝不污染系统 HKLM。
    ASSERT_EQ(ERROR_SUCCESS, ::RegOverridePredefKey(HKEY_LOCAL_MACHINE, testKeyRes.Value().Get()));
    auto restoreOverride = MakeScopeExit([]() noexcept { (void)::RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr); });

    const HRESULT regHr = registerServer();
    restoreOverride.Dismiss();
    ASSERT_EQ(ERROR_SUCCESS, ::RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr));

    const RegistryRoot testRoot{HKEY_CURRENT_USER, testRootPath};
    if (!elevatedRes.Value())
    {
        EXPECT_EQ(E_ACCESSDENIED, regHr);
        EXPECT_EQ(E_ACCESSDENIED, unregisterServer());
        const auto status = QueryRegistration(modulePathRes.Value(), testRoot);
        ASSERT_TRUE(status.Ok());
        EXPECT_FALSE(status.Value().comRegistered);
        EXPECT_FALSE(status.Value().ssoRegistered);
        EXPECT_EQ(S_OK, m_canUnload());
        return;
    }

    ASSERT_EQ(S_OK, regHr);
    const auto registered = QueryRegistration(modulePathRes.Value(), testRoot);
    ASSERT_TRUE(registered.Ok());
    EXPECT_TRUE(registered.Value().comRegistered);
    EXPECT_TRUE(registered.Value().ssoRegistered);
    EXPECT_TRUE(registered.Value().pathMatches);

    ASSERT_EQ(ERROR_SUCCESS, ::RegOverridePredefKey(HKEY_LOCAL_MACHINE, testKeyRes.Value().Get()));
    auto restoreUnregOverride =
        MakeScopeExit([]() noexcept { (void)::RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr); });
    const HRESULT unregHr = unregisterServer();
    restoreUnregOverride.Dismiss();
    ASSERT_EQ(ERROR_SUCCESS, ::RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr));

    ASSERT_EQ(S_OK, unregHr);
    const auto unregistered = QueryRegistration(modulePathRes.Value(), testRoot);
    ASSERT_TRUE(unregistered.Ok());
    EXPECT_FALSE(unregistered.Value().comRegistered);
    EXPECT_FALSE(unregistered.Value().ssoRegistered);
    EXPECT_FALSE(unregistered.Value().pathMatches);
    EXPECT_EQ(S_OK, m_canUnload());
}

TEST_F(LoaderDll, ShellCommandsAreInertOutsideExplorer)
{
    wil::com_ptr_nothrow<IClassFactory> factory;
    ASSERT_EQ(S_OK, m_factory(CLSID_GlassLoaderShellService, IID_PPV_ARGS(factory.put())));
    EXPECT_EQ(S_FALSE, m_canUnload());
    wil::com_ptr_nothrow<IOleCommandTarget> target;
    EXPECT_EQ(CLASS_E_NOAGGREGATION, factory->CreateInstance(factory.get(), IID_PPV_ARGS(target.put())));
    EXPECT_FALSE(target);
    ASSERT_EQ(S_OK, factory->CreateInstance(nullptr, IID_PPV_ARGS(target.put())));
    factory.reset();
    EXPECT_EQ(S_FALSE, m_canUnload());
    EXPECT_EQ(E_NOTIMPL, target->QueryStatus(&CGID_ShellServiceObject, 0, nullptr, nullptr));
    EXPECT_EQ(OLECMDERR_E_UNKNOWNGROUP, target->Exec(nullptr, OLECMDID_NEW, 0, nullptr, nullptr));
    EXPECT_EQ(OLECMDERR_E_UNKNOWNGROUP, target->Exec(&GUID_NULL, OLECMDID_NEW, 0, nullptr, nullptr));
    EXPECT_EQ(OLECMDERR_E_NOTSUPPORTED, target->Exec(&CGID_ShellServiceObject, 0, 0, nullptr, nullptr));
    EXPECT_EQ(S_OK, target->Exec(&CGID_ShellServiceObject, OLECMDID_NEW, 0, nullptr, nullptr));
    // 在 CLOSE 有机会清理之前检查真实 DLL 的单实例互斥体，避免误查测试程序静态链接的 Runtime。
    const auto name = std::format(gp::contracts::ids::kEngineInstanceMutexFormat, ::GetCurrentProcessId());
    wil::unique_handle instance(::OpenMutexW(SYNCHRONIZE, FALSE, name.c_str()));
    const auto error = ::GetLastError();
    EXPECT_FALSE(instance);
    EXPECT_EQ(ERROR_FILE_NOT_FOUND, error);
    target.reset();
    EXPECT_EQ(S_OK, m_canUnload());
    ASSERT_EQ(S_OK, m_factory(CLSID_GlassLoaderShellService, IID_PPV_ARGS(factory.put())));
    ASSERT_EQ(S_OK, factory->CreateInstance(nullptr, IID_PPV_ARGS(target.put())));
    EXPECT_EQ(S_OK, target->Exec(&CGID_ShellServiceObject, OLECMDID_SAVE, 0, nullptr, nullptr));
}

TEST_F(LoaderDll, RepeatedOpenAndTapDoNotPinRejectedProcess)
{
    for (int i = 0; i < 2; ++i)
    {
        wil::com_ptr_nothrow<IClassFactory> factory;
        ASSERT_EQ(S_OK, m_factory(CLSID_GlassLoaderShellService, IID_PPV_ARGS(factory.put())));
        wil::com_ptr_nothrow<IOleCommandTarget> target;
        ASSERT_EQ(S_OK, factory->CreateInstance(nullptr, IID_PPV_ARGS(target.put())));
        EXPECT_EQ(S_OK, target->Exec(&CGID_ShellServiceObject, OLECMDID_NEW, 0, nullptr, nullptr));
        factory.reset();
        ASSERT_EQ(S_OK, m_factory(CLSID_GlassXamlTap, IID_PPV_ARGS(factory.put())));
    }
    EXPECT_EQ(S_OK, m_canUnload());
    m_module.reset();
    EXPECT_EQ(nullptr, ::GetModuleHandleW(gp::contracts::ids::kLoaderDllName));
}

TEST_F(LoaderDll, TapKeepsModuleAliveAfterFactoryRelease)
{
    wil::com_ptr_nothrow<IClassFactory> factory;
    ASSERT_EQ(S_OK, m_factory(CLSID_GlassXamlTap, IID_PPV_ARGS(factory.put())));
    EXPECT_EQ(S_FALSE, m_canUnload());
    wil::com_ptr_nothrow<IObjectWithSite> tap;
    ASSERT_EQ(S_OK, factory->CreateInstance(nullptr, IID_PPV_ARGS(tap.put())));
    factory.reset();
    EXPECT_EQ(S_FALSE, m_canUnload());
    tap.reset();
    EXPECT_EQ(S_OK, m_canUnload());
}

TEST_F(LoaderDll, ServerLocksOutliveBothFactories)
{
    for (const auto& clsid : {CLSID_GlassLoaderShellService, CLSID_GlassXamlTap})
    {
        wil::com_ptr_nothrow<IClassFactory> factory;
        ASSERT_EQ(S_OK, m_factory(clsid, IID_PPV_ARGS(factory.put())));
        ASSERT_EQ(S_OK, factory->LockServer(TRUE));
        factory.reset();
        EXPECT_EQ(S_FALSE, m_canUnload());
        ASSERT_EQ(S_OK, m_factory(clsid, IID_PPV_ARGS(factory.put())));
        EXPECT_EQ(S_OK, factory->LockServer(FALSE));
        factory.reset();
        EXPECT_EQ(S_OK, m_canUnload());
    }
}
} // namespace
