#include <gp/base/core/strings.h>
#include <gp/base/os/module.h>
#include <gp/base/os/process.h>

#include <gtest/gtest.h>

#include <algorithm>

namespace
{

using gp::base::core::EndsWithIgnoreCase;
using gp::base::core::EqualsIgnoreCase;
using gp::base::core::StartsWithIgnoreCase;
using gp::base::os::FindProcessesByName;
using gp::base::os::GetCurrentModule;
using gp::base::os::GetCurrentProcessName;
using gp::base::os::GetModuleDirectory;
using gp::base::os::GetModulePath;
using gp::base::os::GetProcessImagePath;
using gp::base::os::GetWindowProcessId;
using gp::base::os::IsProcessElevated;

TEST(ProcessModuleTest, ModulePathDirectoryAndProcessNameMatchCurrentProcess)
{
    const HMODULE currentMod = GetCurrentModule();
    ASSERT_NE(currentMod, nullptr);

    const auto exePathRes = GetModulePath(nullptr);
    const auto modPathRes = GetModulePath(currentMod);
    ASSERT_TRUE(exePathRes.Ok());
    ASSERT_TRUE(modPathRes.Ok());
    EXPECT_TRUE(EqualsIgnoreCase(exePathRes.Value(), modPathRes.Value()));
    EXPECT_TRUE(EndsWithIgnoreCase(exePathRes.Value(), L".exe"));

    const auto dirRes = GetModuleDirectory(currentMod);
    ASSERT_TRUE(dirRes.Ok());
    EXPECT_TRUE(StartsWithIgnoreCase(exePathRes.Value(), dirRes.Value()));

    const auto nameRes = GetCurrentProcessName();
    ASSERT_TRUE(nameRes.Ok());
    EXPECT_TRUE(EndsWithIgnoreCase(exePathRes.Value(), nameRes.Value()));
    EXPECT_TRUE(EndsWithIgnoreCase(nameRes.Value(), L"gp_test_base_os.exe"));

    // GetProcessImagePath 与当前模块路径一致
    const DWORD selfPid = ::GetCurrentProcessId();
    const auto imagePathRes = GetProcessImagePath(selfPid);
    ASSERT_TRUE(imagePathRes.Ok());
    EXPECT_TRUE(EqualsIgnoreCase(imagePathRes.Value(), exePathRes.Value()));

    // FindProcessesByName 忽略大小写可查到当前测试进程
    const auto pids = FindProcessesByName(L"GP_TEST_BASE_OS.EXE");
    EXPECT_NE(std::find(pids.begin(), pids.end(), selfPid), pids.end());

    // IsProcessElevated 对当前进程返回有效布尔结果；空句柄返回 E_INVALIDARG
    const auto elevatedRes = IsProcessElevated(::GetCurrentProcess());
    EXPECT_TRUE(elevatedRes.Ok());
    EXPECT_EQ(IsProcessElevated(nullptr).Error(), E_INVALIDARG);

    EXPECT_EQ(GetWindowProcessId(nullptr), 0UL);
    EXPECT_EQ(GetProcessImagePath(0).Error(), E_INVALIDARG);
}

} // namespace
