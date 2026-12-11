#include <gp/base/os/os_info.h>

#include <gtest/gtest.h>

namespace
{

using gp::base::os::ClassifyBuild;
using gp::base::os::MeetsMinimumBuild;
using gp::base::os::OsInfo;
using gp::base::os::QueryOsInfo;
using gp::base::os::WindowsRelease;

TEST(OsInfoTest, QueryOsInfoReturnsValidVersion)
{
    const auto res = QueryOsInfo();
    ASSERT_TRUE(res.Ok());

    const OsInfo& info = res.Value();
    EXPECT_EQ(info.major, 10U);
    EXPECT_GT(info.build, 0U);
    EXPECT_NE(info.nativeMachine, IMAGE_FILE_MACHINE_UNKNOWN);
    EXPECT_FALSE(info.editionId.empty());
}

TEST(OsInfoTest, ClassifyBuildCoversAllEntriesAndBoundaries)
{
    EXPECT_EQ(ClassifyBuild(0U), WindowsRelease::Unknown);
    EXPECT_EQ(ClassifyBuild(19040U), WindowsRelease::Unknown);

    EXPECT_EQ(ClassifyBuild(19041U), WindowsRelease::Win10);
    EXPECT_EQ(ClassifyBuild(19042U), WindowsRelease::Win10);
    EXPECT_EQ(ClassifyBuild(19045U), WindowsRelease::Win10);

    EXPECT_EQ(ClassifyBuild(19046U), WindowsRelease::Unknown);
    EXPECT_EQ(ClassifyBuild(21999U), WindowsRelease::Unknown);

    EXPECT_EQ(ClassifyBuild(22000U), WindowsRelease::Win11_21H2);
    EXPECT_EQ(ClassifyBuild(22001U), WindowsRelease::Unknown);
    EXPECT_EQ(ClassifyBuild(22620U), WindowsRelease::Unknown);

    EXPECT_EQ(ClassifyBuild(22621U), WindowsRelease::Win11_22H2);
    EXPECT_EQ(ClassifyBuild(22622U), WindowsRelease::Unknown);
    EXPECT_EQ(ClassifyBuild(22630U), WindowsRelease::Unknown);

    EXPECT_EQ(ClassifyBuild(22631U), WindowsRelease::Win11_23H2);
    EXPECT_EQ(ClassifyBuild(22632U), WindowsRelease::Unknown);
    EXPECT_EQ(ClassifyBuild(26099U), WindowsRelease::Unknown);

    EXPECT_EQ(ClassifyBuild(26100U), WindowsRelease::Win11_24H2);
    EXPECT_EQ(ClassifyBuild(26101U), WindowsRelease::Unknown);
    EXPECT_EQ(ClassifyBuild(26199U), WindowsRelease::Unknown);

    EXPECT_EQ(ClassifyBuild(26200U), WindowsRelease::Win11_25H2);
    EXPECT_EQ(ClassifyBuild(26201U), WindowsRelease::Win11_Future);
    EXPECT_EQ(ClassifyBuild(30000U), WindowsRelease::Win11_Future);
}

TEST(OsInfoTest, MeetsMinimumBuildChecksThreshold)
{
    OsInfo info;
    info.major = 10U;
    info.build = 22621U;

    EXPECT_TRUE(MeetsMinimumBuild(info, 19041U));
    EXPECT_TRUE(MeetsMinimumBuild(info, 22621U));
    EXPECT_FALSE(MeetsMinimumBuild(info, 22631U));
}

} // namespace
