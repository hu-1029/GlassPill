#include <gp/base/core/strings.h>
#include <gp/base/ipc/security.h>
#include <gp/base/ipc/seqlock.h>
#include <gp/base/ipc/shared_memory.h>

#include <gtest/gtest.h>
#include <wil/resource.h>

#include <cstdint>
#include <objbase.h>
#include <sddl.h>
#include <string>

namespace
{

using gp::base::core::FormatGuid;
using gp::base::ipc::CreateCurrentUserOnlyDescriptor;
using gp::base::ipc::SeqLock;
using gp::base::ipc::SharedHeader;
using gp::base::ipc::SharedSection;

constexpr uint32_t kTestMagic = 0x54535047U; // 'GPST'

std::wstring MakeTestObjectName()
{
    GUID guid = {};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    return L"Local\\GlassPill.Test." + FormatGuid(guid);
}

struct PlainSharedData
{
    uint64_t counter;
    uint32_t tag;
    uint32_t flags;
};

struct LargerSharedData
{
    uint64_t counter;
    uint64_t extraA;
    uint64_t extraB;
};

struct EmbeddedHeaderData
{
    SharedHeader header;
    uint32_t hostPid;
    uint32_t enginePid;
};

struct SharedSeqPayload
{
    SeqLock<PlainSharedData> stateLock;
    uint32_t marker;
};

TEST(SecurityDescriptorTest, RestrictsDaclToCurrentUserAndSystem)
{
    auto sdRes = CreateCurrentUserOnlyDescriptor();
    ASSERT_TRUE(sdRes.Ok());
    ASSERT_NE(sdRes.Value().get(), nullptr);
    EXPECT_NE(::IsValidSecurityDescriptor(sdRes.Value().get()), FALSE);

    wil::unique_hlocal_string sddlText;
    ULONG sddlLen = 0U;
    const BOOL converted = ::ConvertSecurityDescriptorToStringSecurityDescriptorW(
        sdRes.Value().get(), SDDL_REVISION_1, DACL_SECURITY_INFORMATION, sddlText.put(), &sddlLen);
    ASSERT_NE(converted, FALSE);
    ASSERT_NE(sddlText.get(), nullptr);

    const std::wstring sddl(sddlText.get());
    EXPECT_NE(sddl.find(L"D:P"), std::wstring::npos);
    EXPECT_NE(sddl.find(L"(A;;GA;;;SY)"), std::wstring::npos);
    // 确认未向 Everyone (WD)、Authenticated Users (AU) 或 Anonymous (AN) 开放访问
    EXPECT_EQ(sddl.find(L";WD)"), std::wstring::npos);
    EXPECT_EQ(sddl.find(L";AU)"), std::wstring::npos);
    EXPECT_EQ(sddl.find(L";AN)"), std::wstring::npos);
}

TEST(SharedMemoryTest, CreateOrOpenAndOpenExistingShareSameMemory)
{
    const std::wstring name = MakeTestObjectName();

    auto missingRes = SharedSection<PlainSharedData>::OpenExisting(name, kTestMagic, 1U);
    EXPECT_TRUE(missingRes.Failed());
    EXPECT_EQ(missingRes.Error(), HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));

    auto creatorRes = SharedSection<PlainSharedData>::CreateOrOpen(name, kTestMagic, 1U);
    ASSERT_TRUE(creatorRes.Ok());
    auto creator = std::move(creatorRes).Value();
    EXPECT_TRUE(creator.IsValid());
    EXPECT_TRUE(creator.CreatedNew());
    ASSERT_NE(creator.Get(), nullptr);

    // 新建共享内存默认已清零
    EXPECT_EQ(creator.Get()->counter, 0ULL);
    EXPECT_EQ(creator.Get()->tag, 0U);

    creator.Get()->counter = 0x1122334455667788ULL;
    creator.Get()->tag = 42U;

    auto openerRes = SharedSection<PlainSharedData>::OpenExisting(name, kTestMagic, 1U);
    ASSERT_TRUE(openerRes.Ok());
    auto opener = std::move(openerRes).Value();
    EXPECT_TRUE(opener.IsValid());
    EXPECT_FALSE(opener.CreatedNew());
    ASSERT_NE(opener.Get(), nullptr);

    EXPECT_EQ(opener.Get()->counter, 0x1122334455667788ULL);
    EXPECT_EQ(opener.Get()->tag, 42U);

    // 通过第二个映射视图写入，验证第一个视图即时可见同一物理内存页
    opener.Get()->flags = 0xCAFEBABEU;
    EXPECT_EQ(creator.Get()->flags, 0xCAFEBABEU);

    // 再次 CreateOrOpen 同一对象应走打开路径，CreatedNew() 为 false
    auto secondCreateOrOpen = SharedSection<PlainSharedData>::CreateOrOpen(name, kTestMagic, 1U);
    ASSERT_TRUE(secondCreateOrOpen.Ok());
    EXPECT_FALSE(secondCreateOrOpen.Value().CreatedNew());
    EXPECT_EQ(secondCreateOrOpen.Value().Get()->flags, 0xCAFEBABEU);
}

TEST(SharedMemoryTest, HeaderMismatchReturnsRevisionMismatch)
{
    const std::wstring name = MakeTestObjectName();

    auto creatorRes = SharedSection<PlainSharedData>::CreateOrOpen(name, kTestMagic, 1U);
    ASSERT_TRUE(creatorRes.Ok());

    // 版本号不匹配
    auto badVerOpen = SharedSection<PlainSharedData>::OpenExisting(name, kTestMagic, 2U);
    EXPECT_TRUE(badVerOpen.Failed());
    EXPECT_EQ(badVerOpen.Error(), HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));

    auto badVerCreateOrOpen = SharedSection<PlainSharedData>::CreateOrOpen(name, kTestMagic, 2U);
    EXPECT_TRUE(badVerCreateOrOpen.Failed());
    EXPECT_EQ(badVerCreateOrOpen.Error(), HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));

    // 魔数不匹配
    auto badMagicOpen = SharedSection<PlainSharedData>::OpenExisting(name, kTestMagic ^ 0xFFFFFFFFU, 1U);
    EXPECT_TRUE(badMagicOpen.Failed());
    EXPECT_EQ(badMagicOpen.Error(), HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));

    // 结构大小不匹配（即使较大结构超出原始映射请求大小，也能优雅检出并返回 ERROR_REVISION_MISMATCH）
    auto badSizeOpen = SharedSection<LargerSharedData>::OpenExisting(name, kTestMagic, 1U);
    EXPECT_TRUE(badSizeOpen.Failed());
    EXPECT_EQ(badSizeOpen.Error(), HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
}

TEST(SharedMemoryTest, SupportsEmbeddedHeaderAndEmbeddedSeqLock)
{
    // 1. 首字段内嵌 SharedHeader 的契约结构布局测试
    const std::wstring embeddedName = MakeTestObjectName();
    auto embeddedRes = SharedSection<EmbeddedHeaderData>::CreateOrOpen(embeddedName, kTestMagic, 3U);
    ASSERT_TRUE(embeddedRes.Ok());
    auto& embedded = embeddedRes.Value();
    EXPECT_EQ(reinterpret_cast<const void*>(&embedded.Get()->header), reinterpret_cast<const void*>(embedded.Header()));
    EXPECT_EQ(embedded.Get()->header.magic, kTestMagic);
    EXPECT_EQ(embedded.Get()->header.version, 3U);
    EXPECT_EQ(embedded.Get()->header.size, static_cast<uint32_t>(sizeof(EmbeddedHeaderData)));

    // 2. SeqLock 直接放入 SharedSection 的 T 中跨视图同步
    const std::wstring seqName = MakeTestObjectName();
    auto writerSecRes = SharedSection<SharedSeqPayload>::CreateOrOpen(seqName, kTestMagic, 1U);
    ASSERT_TRUE(writerSecRes.Ok());
    auto readerSecRes = SharedSection<SharedSeqPayload>::OpenExisting(seqName, kTestMagic, 1U);
    ASSERT_TRUE(readerSecRes.Ok());

    writerSecRes.Value().Get()->stateLock.Write(PlainSharedData{999ULL, 7U, 8U});
    const PlainSharedData snap = readerSecRes.Value().Get()->stateLock.Read();
    EXPECT_EQ(snap.counter, 999ULL);
    EXPECT_EQ(snap.tag, 7U);
    EXPECT_EQ(snap.flags, 8U);
}

} // namespace
