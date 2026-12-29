#include <gp/base/core/scope.h>
#include <gp/base/os/os_info.h>
#include <gp/services/catalog/catalog.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <objbase.h>
#include <semaphore>

namespace
{
using namespace gp::services::catalog;
using namespace gp::contracts::ipc;
using namespace std::chrono_literals;

TEST(CatalogNative, IsolatedReadOnlySmoke)
{
    wchar_t flag[2]{};
    if (GetEnvironmentVariableW(L"GP_CATALOG_ISOLATED_WIN11", flag, 2) != 1 || flag[0] != L'1')
        GTEST_SKIP() << "Requires an isolated Windows 11 lab";
    const auto os = gp::base::os::QueryOsInfo();
    ASSERT_TRUE(os);
    ASSERT_FALSE(os.Value().isServer);
    ASSERT_GE(os.Value().build, 22621U);
    ASSERT_TRUE(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
    const auto finish = gp::base::core::MakeScopeExit([]() noexcept { CoUninitialize(); });
    const auto owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    ASSERT_NE(owner, nullptr);
    const auto close = gp::base::core::MakeScopeExit([&]() noexcept { DestroyWindow(owner); });
    std::counting_semaphore<> ready{0};
    Options options;
    options.session = 1;
    options.target = {
        kCatalogModule, os.Value().build, os.Value().ubr, os.Value().nativeMachine, 1, kAdapterVersion, 0};
    options.changed = [&](CatalogKind, HRESULT) { ready.release(); };
    // 仅本测试进程注入读权限，不授予启动能力，不保存为目标机验证证据。
    std::vector<settings::CapabilityProbe> probes;
    for (auto capability : {Applications, Desktop, Icons})
        probes.push_back({options.target, capability, settings::ProbeOutcome::Verified, 1});
    auto service = StartShell(owner, WM_APP + 1, options, probes);
    ASSERT_EQ(service.Error(), S_OK);
    for (int i = 0; i < 2; ++i)
        ASSERT_TRUE(ready.try_acquire_for(30s));
    const auto apps = service.Value()->Read(CatalogKind::Applications);
    const auto desktop = service.Value()->Read(CatalogKind::Desktop);
    ASSERT_EQ(apps.Error(), S_OK);
    ASSERT_EQ(desktop.Error(), S_OK);
    EXPECT_EQ(service.Value()->CachedBytes().Value(), 0U);
    const auto& entries = apps.Value()->entries;
    const auto app = std::find_if(entries.begin(), entries.end(), [](const auto& entry) {
        return entry.origin == CatalogOrigin::Packaged && entry.availability == S_OK;
    });
    ASSERT_NE(app, entries.end());
    CatalogOpen request{sizeof(CatalogOpen), 1, 1, 0, app->ref};
    EXPECT_EQ(service.Value()->Dispatch(request, sizeof(request), Intent::Preview), E_ACCESSDENIED);
    EXPECT_EQ(service.Value()->Dispatch(request, sizeof(request), Intent::Import), E_ACCESSDENIED);
    for (auto pixels : {32U, 64U})
    {
        auto icon = service.Value()->Request({app->ref, pixels});
        ASSERT_EQ(icon.Error(), S_OK);
        ASSERT_EQ(icon.Value().wait_for(30s), std::future_status::ready);
        ASSERT_EQ(icon.Value().get().Error(), S_OK);
    }
    EXPECT_GT(service.Value()->CachedBytes().Value(), 0U);
    service.Value().reset();
    EXPECT_TRUE(IsWindow(owner));
}
} // namespace
