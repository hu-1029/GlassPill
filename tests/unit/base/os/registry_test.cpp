#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/registry.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <objbase.h>
#include <string>
#include <vector>

namespace
{

using gp::base::core::FormatGuid;
using gp::base::core::MakeScopeExit;
using gp::base::os::RegKey;
using gp::base::os::RegView;

std::wstring MakeUniqueTestGuid()
{
    GUID guid = {};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    return FormatGuid(guid);
}

TEST(RegistryTest, FullCrudEnumerationAndCleanup)
{
    const std::wstring guidName = MakeUniqueTestGuid();
    const std::wstring parentPath = L"Software\\GlassPill.Test";
    const std::wstring testRootPath = parentPath + L"\\" + guidName;

    // 测试结束后无论成功与否均递归清理 HKCU\Software\GlassPill.Test\<GUID>
    const auto cleanupGuard = MakeScopeExit([&]() noexcept {
        if (auto parent = RegKey::Open(HKEY_CURRENT_USER, parentPath, KEY_WRITE | DELETE); parent.Ok())
        {
            (void)parent.Value().DeleteSubTree(guidName);
        }
    });

    auto keyRes = RegKey::Create(HKEY_CURRENT_USER, testRootPath, KEY_ALL_ACCESS, RegView::Force64);
    ASSERT_TRUE(keyRes.Ok());
    const RegKey& key = keyRes.Value();
    EXPECT_TRUE(key.IsValid());

    // 值不存在时返回 ERROR_FILE_NOT_FOUND
    const auto missing = key.ReadDword(L"DoesNotExist");
    EXPECT_TRUE(missing.Failed());
    EXPECT_EQ(missing.Error(), HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));

    // DWORD 写读
    ASSERT_TRUE(SUCCEEDED(key.WriteDword(L"DwordVal", 0x12345678U)));
    const auto dwordRes = key.ReadDword(L"DwordVal");
    ASSERT_TRUE(dwordRes.Ok());
    EXPECT_EQ(dwordRes.Value(), 0x12345678U);

    // QWORD 写读
    constexpr uint64_t kQword = 0x1122334455667788ULL;
    ASSERT_TRUE(SUCCEEDED(key.WriteQword(L"QwordVal", kQword)));
    const auto qwordRes = key.ReadQword(L"QwordVal");
    ASSERT_TRUE(qwordRes.Ok());
    EXPECT_EQ(qwordRes.Value(), kQword);

    // String 写读（含中文与空串）
    const std::wstring kStr = L"GlassPill-\u6d4b\u8bd5";
    ASSERT_TRUE(SUCCEEDED(key.WriteString(L"StrVal", kStr)));
    const auto strRes = key.ReadString(L"StrVal");
    ASSERT_TRUE(strRes.Ok());
    EXPECT_EQ(strRes.Value(), kStr);

    ASSERT_TRUE(SUCCEEDED(key.WriteString(L"EmptyStrVal", L"")));
    const auto emptyStrRes = key.ReadString(L"EmptyStrVal");
    ASSERT_TRUE(emptyStrRes.Ok());
    EXPECT_TRUE(emptyStrRes.Value().empty());

    // MultiString 写读
    const std::vector<std::wstring> kMulti = {L"alpha", L"beta", L"gamma"};
    ASSERT_TRUE(SUCCEEDED(key.WriteMultiString(L"MultiVal", kMulti)));
    const auto multiRes = key.ReadMultiString(L"MultiVal");
    ASSERT_TRUE(multiRes.Ok());
    EXPECT_EQ(multiRes.Value(), kMulti);

    // Binary 写读（含非空与空缓冲）
    const std::array<std::byte, 4> kBin = {std::byte{0xDE}, std::byte{0xAD}, std::byte{0xBE}, std::byte{0xEF}};
    ASSERT_TRUE(SUCCEEDED(key.WriteBinary(L"BinVal", kBin)));
    const auto binRes = key.ReadBinary(L"BinVal");
    ASSERT_TRUE(binRes.Ok());
    ASSERT_EQ(binRes.Value().size(), kBin.size());
    EXPECT_TRUE(std::equal(binRes.Value().begin(), binRes.Value().end(), kBin.begin()));

    ASSERT_TRUE(SUCCEEDED(key.WriteBinary(L"EmptyBinVal", {})));
    const auto emptyBinRes = key.ReadBinary(L"EmptyBinVal");
    ASSERT_TRUE(emptyBinRes.Ok());
    EXPECT_TRUE(emptyBinRes.Value().empty());

    // 类型不匹配时返回失败
    EXPECT_TRUE(key.ReadString(L"DwordVal").Failed());

    // 枚举值名
    const auto valNamesRes = key.EnumValueNames();
    ASSERT_TRUE(valNamesRes.Ok());
    const auto& valNames = valNamesRes.Value();
    EXPECT_EQ(valNames.size(), 7U);
    EXPECT_NE(std::find(valNames.begin(), valNames.end(), L"DwordVal"), valNames.end());
    EXPECT_NE(std::find(valNames.begin(), valNames.end(), L"BinVal"), valNames.end());

    // 删除值后再次读取返回 ERROR_FILE_NOT_FOUND
    ASSERT_TRUE(SUCCEEDED(key.DeleteValue(L"DwordVal")));
    const auto afterDelete = key.ReadDword(L"DwordVal");
    EXPECT_TRUE(afterDelete.Failed());
    EXPECT_EQ(afterDelete.Error(), HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));

    // 创建子键、枚举子键与递归删除子树
    auto childA = RegKey::Create(key.Get(), L"ChildA\\GrandChild", KEY_ALL_ACCESS);
    ASSERT_TRUE(childA.Ok());
    auto childB = RegKey::Create(key.Get(), L"ChildB", KEY_ALL_ACCESS);
    ASSERT_TRUE(childB.Ok());
    childA.Value().Close();
    childB.Value().Close();

    const auto subKeysRes = key.EnumSubKeyNames();
    ASSERT_TRUE(subKeysRes.Ok());
    EXPECT_EQ(subKeysRes.Value().size(), 2U);

    ASSERT_TRUE(SUCCEEDED(key.DeleteSubTree(L"ChildA")));
    const auto subKeysAfter = key.EnumSubKeyNames();
    ASSERT_TRUE(subKeysAfter.Ok());
    ASSERT_EQ(subKeysAfter.Value().size(), 1U);
    EXPECT_EQ(subKeysAfter.Value()[0], L"ChildB");
}

} // namespace
