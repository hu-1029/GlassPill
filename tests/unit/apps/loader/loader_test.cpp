#include <gp/contracts/ids/ids.h>

#include <gtest/gtest.h>
#include <wil/com.h>
#include <wil/resource.h>

#include <docobj.h>
#include <format>
#include <ocidl.h>
#include <shlguid.h>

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

TEST_F(LoaderDll, RegistrationIsInertAndUnknownClassesFail)
{
    for (const char* name : {"DllRegisterServer", "DllUnregisterServer"})
    {
        const auto entry = reinterpret_cast<Entry>(::GetProcAddress(m_module.get(), name));
        ASSERT_NE(nullptr, entry);
        EXPECT_EQ(E_NOTIMPL, entry());
    }
    void* result = this;
    EXPECT_EQ(CLASS_E_CLASSNOTAVAILABLE, m_factory(GUID_NULL, __uuidof(IClassFactory), &result));
    EXPECT_EQ(nullptr, result);
    EXPECT_EQ(E_POINTER, m_factory(CLSID_GlassLoaderShellService, __uuidof(IClassFactory), nullptr));
    EXPECT_EQ(E_NOINTERFACE, m_factory(CLSID_GlassLoaderShellService, __uuidof(IOleCommandTarget), &result));
    EXPECT_EQ(nullptr, result);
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
