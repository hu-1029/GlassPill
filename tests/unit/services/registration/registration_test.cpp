#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/registry.h>
#include <gp/contracts/ids/ids.h>
#include <gp/services/registration/lifecycle.h>
#include <gp/services/registration/registration.h>
#include <gp/version.h>

#include <gtest/gtest.h>
#include <wil/resource.h>

#include <filesystem>
#include <fstream>
#include <objbase.h>
#include <string>

namespace
{

using gp::base::core::FormatGuid;
using gp::base::os::RegKey;
using gp::base::os::RegView;
using gp::services::registration::kAutoStartValueName;
using gp::services::registration::kClsidRootRelativePath;
using gp::services::registration::kInprocServer32SubKey;
using gp::services::registration::kLoaderDescription;
using gp::services::registration::kSsoRootRelativePath;
using gp::services::registration::kThreadingModelValue;
using gp::services::registration::kThreadingModelValueName;
using gp::services::registration::QueryRegistration;
using gp::services::registration::RegisterLoader;
using gp::services::registration::RegistryRoot;
using gp::services::registration::UnregisterLoader;

constexpr wchar_t kTestParentPath[] = L"Software\\GlassPill.Test";
constexpr wchar_t kLoaderPath[] = L"C:\\Program Files\\GlassPill\\GlassLoader.dll";
constexpr wchar_t kOtherPath[] = L"D:\\OtherFolder\\GlassLoader.dll";

std::wstring MakeUniqueTestGuid()
{
    GUID guid = {};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    return FormatGuid(guid);
}

class RegistrationTest : public testing::Test
{
  protected:
    void SetUp() override
    {
        m_guidName = MakeUniqueTestGuid();
        ASSERT_FALSE(m_guidName.empty());
        m_testRootPath = std::wstring(kTestParentPath) + L"\\" + m_guidName;
        auto created = RegKey::Create(HKEY_CURRENT_USER, m_testRootPath, KEY_ALL_ACCESS, RegView::Force64);
        ASSERT_TRUE(created.Ok());
        m_clsidStr = FormatGuid(gp::contracts::ids::CLSID_GlassLoaderShellService);
        ASSERT_FALSE(m_clsidStr.empty());
    }

    void TearDown() override
    {
        if (m_guidName.empty())
        {
            return;
        }
        constexpr REGSAM kCleanupAccess = KEY_READ | KEY_WRITE | DELETE;
        if (auto parent = RegKey::Open(HKEY_CURRENT_USER, kTestParentPath, kCleanupAccess, RegView::Force64);
            parent.Ok())
        {
            (void)parent.Value().DeleteSubTree(m_guidName);
        }
    }

    [[nodiscard]] RegistryRoot Root() const noexcept
    {
        return RegistryRoot{HKEY_CURRENT_USER, m_testRootPath};
    }

    [[nodiscard]] std::wstring ClsidKeyPath() const
    {
        return m_testRootPath + L"\\" + kClsidRootRelativePath + L"\\" + m_clsidStr;
    }

    [[nodiscard]] std::wstring InprocKeyPath() const
    {
        return ClsidKeyPath() + L"\\" + kInprocServer32SubKey;
    }

    [[nodiscard]] std::wstring SsoKeyPath() const
    {
        return m_testRootPath + L"\\" + kSsoRootRelativePath + L"\\" + m_clsidStr;
    }

    std::wstring m_guidName;
    std::wstring m_testRootPath;
    std::wstring m_clsidStr;
};

TEST(LoaderLifecycleTest, OnlyCanonicalLoaderNamesCanBeRetired)
{
    using gp::services::registration::IsLoaderFileName;
    EXPECT_TRUE(IsLoaderFileName(L"GlassLoader.dll"));
    EXPECT_TRUE(IsLoaderFileName(L"GlassLoader.0.1.0.65535.dll"));
    for (const auto name : {L"GlassLoader.1.2.3.dll", L"GlassLoader.0.1.0.65536.dll", L"GlassLoader.01.1.0.2.dll",
                            L"GlassLoader.pending.42.dll", L"GlassLoader.old.134100001234567891.dll",
                            L"..\\GlassLoader.dll", L"GlassLoader.1.2.3.4.dll:stream", L"GlassLoader.1.2.3..dll"})
    {
        EXPECT_FALSE(IsLoaderFileName(name));
    }
}

TEST(LoaderLifecycleTest, LoadedImageCanBeRenamedReplacedAndRetiredAfterRelease)
{
    namespace fs = std::filesystem;
    using gp::services::registration::CleanupRetiredLoaders;
    const auto dir = fs::temp_directory_path() / MakeUniqueTestGuid();
    ASSERT_TRUE(fs::create_directory(dir));
    GP_SCOPE_EXIT
    {
        std::error_code ec;
        fs::remove_all(dir, ec);
    };
    wchar_t system[MAX_PATH]{};
    ASSERT_NE(0U, ::GetSystemDirectoryW(system, MAX_PATH));
    const auto live = dir / L"GlassLoader.dll";
    const auto old = dir / L"GlassLoader.old.134100001234567891.dll";
    ASSERT_TRUE(fs::copy_file(fs::path(system) / L"version.dll", live));
    EXPECT_EQ(gp::services::registration::ResolveLoaderPath(dir.native()), live.native());
    wil::unique_hmodule module(::LoadLibraryW(live.c_str()));
    ASSERT_TRUE(module);
    ASSERT_TRUE(::MoveFileW(live.c_str(), old.c_str()));
    ASSERT_TRUE(fs::copy_file(fs::path(system) / L"winmm.dll", live));
    ASSERT_NE(fs::file_size(live), fs::file_size(old));
    // 同名文件的哈希不同不能证明进程拿到了新模块。旧映像保持加载，用导出函数区分两代。
    const auto active = dir / (L"GlassLoader." GP_VERSION_WSTRING L".dll");
    ASSERT_TRUE(fs::copy_file(live, active));
    const auto path = gp::services::registration::ResolveLoaderPath(dir.native());
    ASSERT_EQ(path, active.native());
    wil::unique_hmodule next(::LoadLibraryW(path.c_str()));
    ASSERT_TRUE(next);
    EXPECT_NE(next.get(), module.get());
    EXPECT_NE(nullptr, ::GetProcAddress(module.get(), "GetFileVersionInfoW"));
    EXPECT_EQ(nullptr, ::GetProcAddress(module.get(), "timeGetTime"));
    EXPECT_NE(nullptr, ::GetProcAddress(next.get(), "timeGetTime"));
    const auto legacy = dir / (L"GlassLoader.old." + MakeUniqueTestGuid() + L".dll");
    std::ofstream(legacy) << "legacy";
    std::ofstream(dir / "GlassLoader.old.unrelated.dll") << "other";
    std::ofstream(dir / "GlassLoader.pending.134100001234567891.dll") << "rollback";
    EXPECT_EQ(S_FALSE, CleanupRetiredLoaders(dir.native()));
    EXPECT_TRUE(fs::exists(old));
    EXPECT_FALSE(fs::exists(legacy));
    module.reset();
    EXPECT_EQ(S_OK, CleanupRetiredLoaders(dir.native()));
    EXPECT_FALSE(fs::exists(old));
    EXPECT_TRUE(fs::exists(active));
    EXPECT_NE(nullptr, ::GetProcAddress(next.get(), "timeGetTime"));
    EXPECT_TRUE(fs::exists(live));
    EXPECT_TRUE(fs::exists(dir / "GlassLoader.old.unrelated.dll"));
    EXPECT_TRUE(fs::exists(dir / "GlassLoader.pending.134100001234567891.dll"));
}

TEST_F(RegistrationTest, DiagnosticsAndSettingsMatchOnlyCurrentMsiLoader)
{
    namespace fs = std::filesystem;
    using gp::services::registration::QueryLoaderRegistration;
    const auto dir = fs::temp_directory_path() / m_guidName;
    ASSERT_TRUE(fs::create_directory(dir));
    GP_SCOPE_EXIT
    {
        std::error_code ec;
        fs::remove_all(dir, ec);
    };
    const auto active = dir / (L"GlassLoader." GP_VERSION_WSTRING L".dll");
    const auto previous = dir / L"GlassLoader.0.0.0.0.dll";
    // 旧文件尚在时也必须以当前 MSI 的运行副本为准。
    ASSERT_TRUE(std::ofstream(active).good());
    ASSERT_TRUE(std::ofstream(previous).good());
    ASSERT_TRUE(std::ofstream(dir / L"GlassLoader.dll").good());
    const auto missing = QueryLoaderRegistration(dir.native(), Root());
    ASSERT_TRUE(missing.Ok());
    EXPECT_FALSE(missing.Value().pathMatches);
    ASSERT_EQ(S_OK, RegisterLoader(previous.native(), Root()));
    const auto stale = QueryLoaderRegistration(dir.native(), Root());
    ASSERT_TRUE(stale.Ok());
    EXPECT_FALSE(stale.Value().pathMatches);
    ASSERT_EQ(S_OK, RegisterLoader(active.native(), Root()));
    const auto current = QueryLoaderRegistration(dir.native(), Root());
    ASSERT_TRUE(current.Ok());
    EXPECT_TRUE(current.Value().pathMatches);
}

TEST_F(RegistrationTest, DefaultRemovalPreservesLogsAndSettingsAndPurgeOnlyDeletesProductData)
{
    namespace fs = std::filesystem;
    using gp::services::registration::CleanupUserData;
    const auto local = fs::temp_directory_path() / m_guidName;
    ASSERT_TRUE(fs::create_directory(local));
    GP_SCOPE_EXIT
    {
        std::error_code ec;
        fs::remove_all(local, ec);
    };
    const auto root = local / L"GlassPill";
    for (const auto name : {L"cache", L"symbols", L"logs", L"user-files"})
    {
        ASSERT_TRUE(fs::create_directories(root / name / L"nested"));
        std::ofstream(root / name / L"nested" / L"file") << "data";
    }
    ASSERT_TRUE(::SetFileAttributesW((root / "symbols" / "nested" / "file").c_str(), FILE_ATTRIBUTE_READONLY));
    auto user = RegKey::Open(HKEY_CURRENT_USER, m_testRootPath, KEY_ALL_ACCESS, RegView::Force64);
    ASSERT_TRUE(user.Ok());
    const auto key = user.Value().Get();
    ASSERT_TRUE(RegKey::Create(key, L"Software\\GlassPill\\General").Ok());
    ASSERT_TRUE(RegKey::Create(key, L"Software\\Other").Ok());
    ASSERT_EQ(S_OK, CleanupUserData(local.native(), key, false));
    EXPECT_FALSE(fs::exists(root / "cache"));
    EXPECT_FALSE(fs::exists(root / "symbols"));
    EXPECT_TRUE(fs::exists(root / "logs" / "nested" / "file"));
    EXPECT_TRUE(RegKey::Open(key, L"Software\\GlassPill\\General").Ok());
    EXPECT_EQ(S_OK, CleanupUserData(local.native(), key, true));
    EXPECT_EQ(S_OK, CleanupUserData(local.native(), key, true));
    EXPECT_FALSE(fs::exists(root / "logs"));
    EXPECT_FALSE(RegKey::Open(key, L"Software\\GlassPill").Ok());
    EXPECT_TRUE(fs::exists(root / "user-files" / "nested" / "file"));
    EXPECT_TRUE(RegKey::Open(key, L"Software\\Other").Ok());
}

TEST_F(RegistrationTest, RegisterQueryMismatchAndUnregisterLifecycle)
{
    // 1. 初始未注册状态
    const auto beforeRes = QueryRegistration(kLoaderPath, Root());
    ASSERT_TRUE(beforeRes.Ok());
    EXPECT_FALSE(beforeRes.Value().comRegistered);
    EXPECT_FALSE(beforeRes.Value().ssoRegistered);
    EXPECT_TRUE(beforeRes.Value().registeredDllPath.empty());
    EXPECT_FALSE(beforeRes.Value().pathMatches);
    EXPECT_FALSE(beforeRes.Value().elevatedRequired);

    // 2. 注册并核对底层注册表结构与值
    ASSERT_EQ(S_OK, RegisterLoader(kLoaderPath, Root()));

    const auto clsidKey = RegKey::Open(HKEY_CURRENT_USER, ClsidKeyPath(), KEY_READ, RegView::Force64);
    ASSERT_TRUE(clsidKey.Ok());
    const auto clsidDesc = clsidKey.Value().ReadString(L"");
    ASSERT_TRUE(clsidDesc.Ok());
    EXPECT_EQ(clsidDesc.Value(), kLoaderDescription);

    const auto inprocKey = RegKey::Open(HKEY_CURRENT_USER, InprocKeyPath(), KEY_READ, RegView::Force64);
    ASSERT_TRUE(inprocKey.Ok());
    const auto inprocPath = inprocKey.Value().ReadString(L"");
    ASSERT_TRUE(inprocPath.Ok());
    EXPECT_EQ(inprocPath.Value(), kLoaderPath);
    const auto threadModel = inprocKey.Value().ReadString(kThreadingModelValueName);
    ASSERT_TRUE(threadModel.Ok());
    EXPECT_EQ(threadModel.Value(), kThreadingModelValue);

    const auto ssoKey = RegKey::Open(HKEY_CURRENT_USER, SsoKeyPath(), KEY_READ, RegView::Force64);
    ASSERT_TRUE(ssoKey.Ok());
    const auto ssoDesc = ssoKey.Value().ReadString(L"");
    ASSERT_TRUE(ssoDesc.Ok());
    EXPECT_EQ(ssoDesc.Value(), kLoaderDescription);
    const auto autoStart = ssoKey.Value().ReadString(kAutoStartValueName);
    ASSERT_TRUE(autoStart.Ok());
    EXPECT_TRUE(autoStart.Value().empty());

    // 3. 路径一致查询（含大小写与斜杠差异）
    const auto matchRes = QueryRegistration(kLoaderPath, Root());
    ASSERT_TRUE(matchRes.Ok());
    EXPECT_TRUE(matchRes.Value().comRegistered);
    EXPECT_TRUE(matchRes.Value().ssoRegistered);
    EXPECT_EQ(matchRes.Value().registeredDllPath, kLoaderPath);
    EXPECT_TRUE(matchRes.Value().pathMatches);
    EXPECT_FALSE(matchRes.Value().elevatedRequired);

    const auto normalizedMatchRes = QueryRegistration(L"c:/program files/glasspill/glassloader.dll", Root());
    ASSERT_TRUE(normalizedMatchRes.Ok());
    EXPECT_TRUE(normalizedMatchRes.Value().pathMatches);

    // 4. 用另一路径查询（pathMatches=false）
    const auto mismatchRes = QueryRegistration(kOtherPath, Root());
    ASSERT_TRUE(mismatchRes.Ok());
    EXPECT_TRUE(mismatchRes.Value().comRegistered);
    EXPECT_TRUE(mismatchRes.Value().ssoRegistered);
    EXPECT_EQ(mismatchRes.Value().registeredDllPath, kLoaderPath);
    EXPECT_FALSE(mismatchRes.Value().pathMatches);

    // 5. 反注册后查询（未注册，且两处键均已删除）
    ASSERT_EQ(S_OK, UnregisterLoader(Root()));

    const auto afterRes = QueryRegistration(kLoaderPath, Root());
    ASSERT_TRUE(afterRes.Ok());
    EXPECT_FALSE(afterRes.Value().comRegistered);
    EXPECT_FALSE(afterRes.Value().ssoRegistered);
    EXPECT_TRUE(afterRes.Value().registeredDllPath.empty());
    EXPECT_FALSE(afterRes.Value().pathMatches);

    EXPECT_EQ(RegKey::Open(HKEY_CURRENT_USER, ClsidKeyPath(), KEY_READ, RegView::Force64).Error(),
              HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
    EXPECT_EQ(RegKey::Open(HKEY_CURRENT_USER, SsoKeyPath(), KEY_READ, RegView::Force64).Error(),
              HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
}

TEST_F(RegistrationTest, RegisterIsIdempotentAndUpdatesPath)
{
    ASSERT_EQ(S_OK, RegisterLoader(kLoaderPath, Root()));
    ASSERT_EQ(S_OK, RegisterLoader(kLoaderPath, Root()));

    const auto firstQuery = QueryRegistration(kLoaderPath, Root());
    ASSERT_TRUE(firstQuery.Ok());
    EXPECT_TRUE(firstQuery.Value().comRegistered);
    EXPECT_TRUE(firstQuery.Value().ssoRegistered);
    EXPECT_TRUE(firstQuery.Value().pathMatches);

    // 使用新路径重复注册应幂等覆盖旧路径
    ASSERT_EQ(S_OK, RegisterLoader(kOtherPath, Root()));

    const auto updatedQuery = QueryRegistration(kOtherPath, Root());
    ASSERT_TRUE(updatedQuery.Ok());
    EXPECT_TRUE(updatedQuery.Value().comRegistered);
    EXPECT_TRUE(updatedQuery.Value().ssoRegistered);
    EXPECT_EQ(updatedQuery.Value().registeredDllPath, kOtherPath);
    EXPECT_TRUE(updatedQuery.Value().pathMatches);

    const auto oldPathQuery = QueryRegistration(kLoaderPath, Root());
    ASSERT_TRUE(oldPathQuery.Ok());
    EXPECT_FALSE(oldPathQuery.Value().pathMatches);
}

TEST_F(RegistrationTest, UnregisterNonExistentIsIdempotent)
{
    // 全新空根下两处注册表父路径均不存在，反注册应返回成功
    EXPECT_EQ(S_OK, UnregisterLoader(Root()));

    ASSERT_EQ(S_OK, RegisterLoader(kLoaderPath, Root()));
    EXPECT_EQ(S_OK, UnregisterLoader(Root()));
    EXPECT_EQ(S_OK, UnregisterLoader(Root()));
}

TEST_F(RegistrationTest, PartialOrCorruptedRegistrationIsReportedAccurately)
{
    ASSERT_EQ(S_OK, RegisterLoader(kLoaderPath, Root()));

    // 删除 SSO 项，仅保留 COM 项
    const std::wstring ssoParentPath = m_testRootPath + L"\\" + kSsoRootRelativePath;
    auto ssoParent = RegKey::Open(HKEY_CURRENT_USER, ssoParentPath, KEY_READ | KEY_WRITE | DELETE, RegView::Force64);
    ASSERT_TRUE(ssoParent.Ok());
    ASSERT_EQ(S_OK, ssoParent.Value().DeleteSubTree(m_clsidStr));

    const auto comOnly = QueryRegistration(kLoaderPath, Root());
    ASSERT_TRUE(comOnly.Ok());
    EXPECT_TRUE(comOnly.Value().comRegistered);
    EXPECT_FALSE(comOnly.Value().ssoRegistered);
    EXPECT_TRUE(comOnly.Value().pathMatches);

    // 破坏 ThreadingModel 后，comRegistered 应为 false，但仍保留已读到的 DLL 路径以便诊断
    auto inprocKey = RegKey::Open(HKEY_CURRENT_USER, InprocKeyPath(), KEY_WRITE, RegView::Force64);
    ASSERT_TRUE(inprocKey.Ok());
    ASSERT_EQ(S_OK, inprocKey.Value().WriteString(kThreadingModelValueName, L"Free"));

    const auto badThreadModel = QueryRegistration(kLoaderPath, Root());
    ASSERT_TRUE(badThreadModel.Ok());
    EXPECT_FALSE(badThreadModel.Value().comRegistered);
    EXPECT_EQ(badThreadModel.Value().registeredDllPath, kLoaderPath);

    // 反注册仅存一侧项也能清理成功
    ASSERT_EQ(S_OK, UnregisterLoader(Root()));

    // 仅创建 SSO 键但缺少 AutoStart 值时 ssoRegistered 应为 false
    auto ssoKey = RegKey::Create(HKEY_CURRENT_USER, SsoKeyPath(), KEY_WRITE, RegView::Force64);
    ASSERT_TRUE(ssoKey.Ok());
    const auto missingAutoStart = QueryRegistration(kLoaderPath, Root());
    ASSERT_TRUE(missingAutoStart.Ok());
    EXPECT_FALSE(missingAutoStart.Value().comRegistered);
    EXPECT_FALSE(missingAutoStart.Value().ssoRegistered);

    ASSERT_EQ(S_OK, ssoKey.Value().WriteString(kAutoStartValueName, L""));
    const auto ssoOnly = QueryRegistration(kLoaderPath, Root());
    ASSERT_TRUE(ssoOnly.Ok());
    EXPECT_FALSE(ssoOnly.Value().comRegistered);
    EXPECT_TRUE(ssoOnly.Value().ssoRegistered);
    EXPECT_FALSE(ssoOnly.Value().pathMatches);
}

TEST_F(RegistrationTest, InvalidArgumentsFailCleanly)
{
    EXPECT_EQ(E_INVALIDARG, RegisterLoader(L"", Root()));
    EXPECT_EQ(E_INVALIDARG, RegisterLoader(L"   \t\r\n", Root()));
    EXPECT_EQ(E_INVALIDARG, RegisterLoader(kLoaderPath, RegistryRoot{nullptr, {}}));
    EXPECT_EQ(E_INVALIDARG, UnregisterLoader(RegistryRoot{nullptr, {}}));

    const auto invalidQuery = QueryRegistration(kLoaderPath, RegistryRoot{nullptr, {}});
    EXPECT_TRUE(invalidQuery.Failed());
    EXPECT_EQ(invalidQuery.Error(), E_INVALIDARG);
}

TEST_F(RegistrationTest, DirectOpenedRootHandleWorks)
{
    auto rootHandle = RegKey::Open(HKEY_CURRENT_USER, m_testRootPath, KEY_ALL_ACCESS, RegView::Force64);
    ASSERT_TRUE(rootHandle.Ok());

    const RegistryRoot directRoot{rootHandle.Value().Get(), {}};
    ASSERT_EQ(S_OK, RegisterLoader(kLoaderPath, directRoot));

    const auto queried = QueryRegistration(kLoaderPath, directRoot);
    ASSERT_TRUE(queried.Ok());
    EXPECT_TRUE(queried.Value().comRegistered);
    EXPECT_TRUE(queried.Value().ssoRegistered);
    EXPECT_TRUE(queried.Value().pathMatches);
    EXPECT_FALSE(queried.Value().elevatedRequired);

    ASSERT_EQ(S_OK, UnregisterLoader(directRoot));
    const auto after = QueryRegistration(kLoaderPath, directRoot);
    ASSERT_TRUE(after.Ok());
    EXPECT_FALSE(after.Value().comRegistered);
    EXPECT_FALSE(after.Value().ssoRegistered);
}

} // namespace
