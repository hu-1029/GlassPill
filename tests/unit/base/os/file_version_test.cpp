#include <gp/base/os/file_version.h>
#include <gp/base/os/paths.h>

#include <gtest/gtest.h>

namespace
{

using gp::base::os::FileVersion;
using gp::base::os::GetFileVersion;
using gp::base::os::GetKnownFolder;
using gp::base::os::JoinPath;

TEST(FileVersionTest, ComparisonOperatorsAreStrictWeakOrder)
{
    constexpr FileVersion kV1{10, 0, 22621, 1};
    constexpr FileVersion kV2{10, 0, 22621, 1};
    constexpr FileVersion kV3{10, 0, 22621, 2};
    constexpr FileVersion kV4{10, 0, 26100, 0};
    constexpr FileVersion kV5{11, 0, 0, 0};

    EXPECT_EQ(kV1, kV2);
    EXPECT_NE(kV1, kV3);
    EXPECT_LT(kV1, kV3);
    EXPECT_LE(kV1, kV2);
    EXPECT_LT(kV3, kV4);
    EXPECT_GT(kV5, kV4);
    EXPECT_GE(kV5, kV4);
}

TEST(FileVersionTest, ReadsKernel32VersionSuccessfully)
{
    const auto sysDirRes = GetKnownFolder(FOLDERID_System);
    ASSERT_TRUE(sysDirRes.Ok());

    const std::wstring kernel32Path = JoinPath(sysDirRes.Value(), L"kernel32.dll");
    const auto versionRes = GetFileVersion(kernel32Path);
    ASSERT_TRUE(versionRes.Ok());

    // 未声明 Win10/11 兼容性清单的测试进程调用 GetFileVersionInfoW 读取 kernel32.dll 时，
    // Windows 兼容层会将其主版本号伪装为 6.2.x，因此此处校验读取成功且主版本 >= 6、构建号 > 0。
    EXPECT_GE(versionRes.Value().major, 6U);
    EXPECT_GT(versionRes.Value().build, 0U);

    EXPECT_EQ(GetFileVersion(L"").Error(), E_INVALIDARG);
    EXPECT_TRUE(GetFileVersion(JoinPath(sysDirRes.Value(), L"definitely_missing_binary_999.dll")).Failed());
}

} // namespace
