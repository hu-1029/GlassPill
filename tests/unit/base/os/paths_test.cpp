#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/paths.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <objbase.h>
#include <string>

namespace
{

using gp::base::core::FormatGuid;
using gp::base::core::MakeScopeExit;
using gp::base::os::EnsureDirectory;
using gp::base::os::GetKnownFolder;
using gp::base::os::JoinPath;

TEST(PathsTest, JoinPathNormalizesBoundarySeparators)
{
    EXPECT_EQ(JoinPath(), L"");
    EXPECT_EQ(JoinPath(L"C:\\", L"Windows"), L"C:\\Windows");
    EXPECT_EQ(JoinPath(L"C:\\Users\\", L"\\Admin\\", L"AppData"), L"C:\\Users\\Admin\\AppData");
    EXPECT_EQ(JoinPath(L"", L"foo", L"", L"bar"), L"foo\\bar");
    EXPECT_EQ(JoinPath(L"\\\\server\\share\\", L"\\dir\\file.txt"), L"\\\\server\\share\\dir\\file.txt");
    EXPECT_EQ(JoinPath(L"\\", L"root_child"), L"\\root_child");
}

TEST(PathsTest, GetKnownFolderReturnsExistingSystemDirectory)
{
    const auto sysRes = GetKnownFolder(FOLDERID_System);
    ASSERT_TRUE(sysRes.Ok());
    EXPECT_FALSE(sysRes.Value().empty());

    const DWORD attrs = ::GetFileAttributesW(sysRes.Value().c_str());
    ASSERT_NE(attrs, INVALID_FILE_ATTRIBUTES);
    EXPECT_NE(attrs & FILE_ATTRIBUTE_DIRECTORY, 0UL);
}

TEST(PathsTest, EnsureDirectoryCreatesNestedTreeAndCleansUp)
{
    std::error_code ec;
    const std::filesystem::path tempRoot = std::filesystem::temp_directory_path(ec);
    ASSERT_FALSE(ec);

    GUID guid = {};
    ASSERT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    const std::wstring baseDir = JoinPath(tempRoot.wstring(), L"GlassPill.Test." + FormatGuid(guid));
    const std::wstring nestedDir = JoinPath(baseDir, L"level1", L"level2", L"level3");

    const auto cleanupGuard = MakeScopeExit([&]() noexcept {
        std::error_code removeEc;
        std::filesystem::remove_all(std::filesystem::path(baseDir), removeEc);
    });

    const auto created = EnsureDirectory(nestedDir);
    ASSERT_TRUE(created.Ok());
    EXPECT_EQ(created.Value(), nestedDir);

    const DWORD attrs = ::GetFileAttributesW(nestedDir.c_str());
    ASSERT_NE(attrs, INVALID_FILE_ATTRIBUTES);
    EXPECT_NE(attrs & FILE_ATTRIBUTE_DIRECTORY, 0UL);

    // 幂等性：重复调用已存在的目录应成功
    const auto secondCall = EnsureDirectory(nestedDir + L"\\");
    ASSERT_TRUE(secondCall.Ok());
    EXPECT_EQ(secondCall.Value(), nestedDir);

    // 同名文件占用时应返回 ERROR_ALREADY_EXISTS
    const std::wstring filePath = JoinPath(nestedDir, L"blocker.txt");
    const HANDLE hFile =
        ::CreateFileW(filePath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(hFile, INVALID_HANDLE_VALUE);
    ::CloseHandle(hFile);

    const auto collision = EnsureDirectory(filePath);
    EXPECT_TRUE(collision.Failed());
    EXPECT_EQ(collision.Error(), HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    EXPECT_EQ(EnsureDirectory(L"").Error(), E_INVALIDARG);
}

} // namespace
