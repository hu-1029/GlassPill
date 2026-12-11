#include <gp/base/os/module.h>
#include <gp/base/pe/module_identity.h>
#include <gp/base/pe/pe_image.h>

#include <gtest/gtest.h>

#include <string>

namespace
{

using gp::base::os::GetCurrentModule;
using gp::base::pe::ComputeIdentity;
using gp::base::pe::ModuleIdentity;
using gp::base::pe::PeImage;

TEST(ModuleIdentityTest, FormatsCacheKeyAndSymbolServerPathToKnownSpec)
{
    ModuleIdentity id;
    id.fileName = L"taskbar.view.dll";
    id.machine = IMAGE_FILE_MACHINE_ARM64; // 0xAA64
    id.timeDateStamp = 0x5F3A2B1CU;
    id.sizeOfImage = 0x00A3C000U;
    id.pdbGuid = {0x11223344U, 0x5566U, 0x7788U, {0x99U, 0xAAU, 0xBBU, 0xCCU, 0xDDU, 0xEEU, 0xFFU, 0x00U}};
    id.pdbAge = 1U;
    id.pdbName = "Taskbar.View.pdb";

    EXPECT_EQ(id.ToCacheKey(), L"taskbar.view.dll|AA64|5F3A2B1C|00A3C000|112233445566778899AABBCCDDEEFF001");
    EXPECT_EQ(id.ToSymbolServerPath(), L"Taskbar.View.pdb/112233445566778899AABBCCDDEEFF001/Taskbar.View.pdb");

    // 多位十六进制 age（无前导零大写）与含目录路径的 pdbName 自动剥离
    id.pdbAge = 0x1AU;
    id.pdbName = "C:\\Symbols\\Build\\Taskbar.View.pdb";
    EXPECT_EQ(id.ToSymbolServerPath(), L"Taskbar.View.pdb/112233445566778899AABBCCDDEEFF001A/Taskbar.View.pdb");

    // 无 PDB 信息时符号服务器路径返回空串
    id.pdbName.clear();
    EXPECT_TRUE(id.ToSymbolServerPath().empty());
}

TEST(ModuleIdentityTest, ComputeIdentityNormalizesFileNameToLowercaseBasename)
{
    auto selfImg = PeImage::FromModule(GetCurrentModule());
    ASSERT_TRUE(selfImg.Ok());

    auto idRes = ComputeIdentity(selfImg.Value(), L"C:\\Program Files\\Vendor\\Sample.Module.DLL");
    ASSERT_TRUE(idRes.Ok());
    const ModuleIdentity& id = idRes.Value();

    EXPECT_EQ(id.fileName, L"sample.module.dll");
    EXPECT_EQ(id.machine, selfImg.Value().Machine());
    EXPECT_EQ(id.sizeOfImage, selfImg.Value().SizeOfImage());
    EXPECT_FALSE(id.pdbName.empty());
    EXPECT_FALSE(id.ToCacheKey().empty());
    EXPECT_FALSE(id.ToSymbolServerPath().empty());

    // 非法输入校验
    PeImage emptyImg;
    EXPECT_TRUE(ComputeIdentity(emptyImg, L"foo.dll").Failed());
    EXPECT_TRUE(ComputeIdentity(selfImg.Value(), L"").Failed());
    EXPECT_TRUE(ComputeIdentity(selfImg.Value(), L"C:\\TrailingSlash\\").Failed());
}

} // namespace
