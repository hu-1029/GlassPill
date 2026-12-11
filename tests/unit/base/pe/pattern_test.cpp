#include <gp/base/pe/pattern.h>
#include <gp/base/pe/pe_image.h>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace
{

using gp::base::pe::DecodeAdrpAdd;
using gp::base::pe::DecodeBl;
using gp::base::pe::ParsePattern;
using gp::base::pe::PeImage;
using gp::base::pe::ResolveRel32;
using gp::base::pe::Scan;
using gp::base::pe::ScanImage;

TEST(PatternTest, RejectsInvalidPatternStrings)
{
    EXPECT_TRUE(ParsePattern("").Failed());
    EXPECT_TRUE(ParsePattern("   \t\r\n  ").Failed());
    EXPECT_TRUE(ParsePattern("48 GG 8B").Failed());
    EXPECT_TRUE(ParsePattern("48 123 8B").Failed());
    EXPECT_TRUE(ParsePattern("48 0x8B").Failed());
    EXPECT_TRUE(ParsePattern("4? 8B").Failed());
    EXPECT_TRUE(ParsePattern("???").Failed());

    const auto valid = ParsePattern("  48 8b ?? ? E8 ??  ");
    ASSERT_TRUE(valid.Ok());
    EXPECT_EQ(valid.Value().Size(), 6U);
}

TEST(PatternTest, ScanMatchesZeroOneTwoAndCapsAtMaxResults)
{
    const std::array<uint8_t, 24> rawBytes = {
        0x90, 0x48, 0x8B, 0x01, 0xE8, 0x10, 0x00, 0x00, // 偏移 1 处第 1 次命中
        0xCC, 0x48, 0x8B, 0x55, 0xE8, 0x20, 0x00, 0x00, // 偏移 9 处第 2 次命中
        0x90, 0x48, 0x8B, 0xFF, 0xE8, 0x30, 0x00, 0x90, // 偏移 17 处第 3 次命中
    };
    const std::span<const std::byte> data(reinterpret_cast<const std::byte*>(rawBytes.data()), rawBytes.size());
    const uintptr_t baseAddr = reinterpret_cast<uintptr_t>(rawBytes.data());

    // 0 次命中
    const auto patZero = ParsePattern("48 89 ?? E9");
    ASSERT_TRUE(patZero.Ok());
    EXPECT_TRUE(Scan(data, patZero.Value()).empty());

    // 1 次命中
    const auto patOne = ParsePattern("48 8B 55 E8 ?");
    ASSERT_TRUE(patOne.Ok());
    const auto hitsOne = Scan(data, patOne.Value());
    ASSERT_EQ(hitsOne.size(), 1U);
    EXPECT_EQ(hitsOne[0], baseAddr + 9U);

    // 多次命中：默认 maxResults = 2 只返回前 2 个，显式传入 4 则返回全部 3 个
    const auto patMulti = ParsePattern("48 8B ?? E8 ??");
    ASSERT_TRUE(patMulti.Ok());
    const auto hitsCapped = Scan(data, patMulti.Value());
    ASSERT_EQ(hitsCapped.size(), 2U);
    EXPECT_EQ(hitsCapped[0], baseAddr + 1U);
    EXPECT_EQ(hitsCapped[1], baseAddr + 9U);

    const auto hitsAll = Scan(data, patMulti.Value(), 4U);
    ASSERT_EQ(hitsAll.size(), 3U);
    EXPECT_EQ(hitsAll[2], baseAddr + 17U);
}

TEST(PatternTest, ScanImageScansOnlyExecutableSections)
{
    constexpr uint32_t kImageSize = 0x3000U;
    std::vector<std::byte> buf(kImageSize, std::byte{0});
    auto* raw = reinterpret_cast<uint8_t*>(buf.data());

    IMAGE_DOS_HEADER dos = {};
    dos.e_magic = IMAGE_DOS_SIGNATURE;
    dos.e_lfanew = 0x80;
    std::memcpy(raw, &dos, sizeof(dos));

    IMAGE_NT_HEADERS64 nt = {};
    nt.Signature = IMAGE_NT_SIGNATURE;
    nt.FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
    nt.FileHeader.NumberOfSections = 2U;
    nt.FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    nt.OptionalHeader.SizeOfImage = kImageSize;
    nt.OptionalHeader.SizeOfHeaders = 0x400U;
    std::memcpy(raw + dos.e_lfanew, &nt, sizeof(nt));

    IMAGE_SECTION_HEADER sections[2] = {};
    std::memcpy(sections[0].Name, ".text", 5U);
    sections[0].VirtualAddress = 0x1000U;
    sections[0].Misc.VirtualSize = 0x1000U;
    sections[0].Characteristics = IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_MEM_READ;

    std::memcpy(sections[1].Name, ".rdata", 6U);
    sections[1].VirtualAddress = 0x2000U;
    sections[1].Misc.VirtualSize = 0x1000U;
    sections[1].Characteristics = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ;
    std::memcpy(raw + dos.e_lfanew + sizeof(nt), sections, sizeof(sections));

    // 在可执行节 .text (0x1100) 与只读数据节 .rdata (0x2100) 放入相同特征字节
    const uint8_t signature[] = {0x48, 0x89, 0x5C, 0x24, 0x08};
    std::memcpy(raw + 0x1100U, signature, sizeof(signature));
    std::memcpy(raw + 0x2100U, signature, sizeof(signature));

    auto imgRes = PeImage::FromMemory(buf);
    ASSERT_TRUE(imgRes.Ok());
    auto patRes = ParsePattern("48 89 5C 24 08");
    ASSERT_TRUE(patRes.Ok());

    const auto hits = ScanImage(imgRes.Value(), patRes.Value());
    ASSERT_EQ(hits.size(), 1U);
    EXPECT_EQ(hits[0] - imgRes.Value().BaseAddress(), 0x1100U);
}

TEST(PatternTest, DecodesX64Rel32AndArm64BlAndAdrpAdd)
{
    // 1. x64 E8 CALL rel32 (+0x1234) 与 E9 JMP rel32 (-0x20) 与 48 8D 0D LEA RCX, [RIP + 0x400]
    const std::array<uint8_t, 5> callPos = {0xE8, 0x34, 0x12, 0x00, 0x00};
    const uintptr_t callAddr = reinterpret_cast<uintptr_t>(callPos.data());
    EXPECT_EQ(ResolveRel32(callAddr, 1U, 5U), std::optional<uintptr_t>{callAddr + 5U + 0x1234U});

    const std::array<uint8_t, 5> jmpNeg = {0xE9, 0xE0, 0xFF, 0xFF, 0xFF}; // rel32 = -32 (0xFFFFFFE0)
    const uintptr_t jmpAddr = reinterpret_cast<uintptr_t>(jmpNeg.data());
    EXPECT_EQ(ResolveRel32(jmpAddr, 1U, 5U), std::optional<uintptr_t>{jmpAddr + 5U - 32U});

    const std::array<uint8_t, 7> leaRip = {0x48, 0x8D, 0x0D, 0x00, 0x04, 0x00, 0x00};
    const uintptr_t leaAddr = reinterpret_cast<uintptr_t>(leaRip.data());
    EXPECT_EQ(ResolveRel32(leaAddr, 3U, 7U), std::optional<uintptr_t>{leaAddr + 7U + 0x400U});

    EXPECT_FALSE(ResolveRel32(0U, 1U, 5U).has_value());
    EXPECT_FALSE(ResolveRel32(callAddr, 0U, 5U).has_value());
    EXPECT_FALSE(ResolveRel32(callAddr, 2U, 5U).has_value());
    EXPECT_FALSE(ResolveRel32(callAddr, 1U, 16U).has_value());

    // 2. ARM64 BL 正向偏移 (+0x40 = 16 words) 与反向偏移 (-0x20 = -8 words)
    const uint32_t blForward = 0x94000010U;
    const uintptr_t blFwdAddr = reinterpret_cast<uintptr_t>(&blForward);
    EXPECT_EQ(DecodeBl(blFwdAddr), std::optional<uintptr_t>{blFwdAddr + 0x40U});

    const uint32_t blBackward = 0x97FFFFF8U; // imm26 = -8 & 0x03FFFFFF = 0x03FFFFF8
    const uintptr_t blBwdAddr = reinterpret_cast<uintptr_t>(&blBackward);
    EXPECT_EQ(DecodeBl(blBwdAddr), std::optional<uintptr_t>{blBwdAddr - 0x20U});

    const uint32_t arm64Nop = 0xD503201FU;
    EXPECT_FALSE(DecodeBl(reinterpret_cast<uintptr_t>(&arm64Nop)).has_value());

    // 3. ARM64 ADRP + ADD 组合解码（正向页 + 页内偏移、反向页 + LSL #12 移位、寄存器失配拒绝）
    // ADRP X8, +5 pages: immlo = 5 & 3 = 1, immhi = 5 >> 2 = 1, Rd = 8
    const uint32_t adrpPlus5 = 0x90000000U | (1U << 29U) | (1U << 5U) | 8U;
    // ADD X0, X8, #0x348: sh = 0, imm12 = 0x348, Rn = 8, Rd = 0
    const uint32_t addOff348 = 0x91000000U | (0x348U << 10U) | (8U << 5U) | 0U;
    const std::array<uint32_t, 2> pairForward = {adrpPlus5, addOff348};
    const uintptr_t pairFwdAddr = reinterpret_cast<uintptr_t>(pairForward.data());
    const uintptr_t fwdPcPage = pairFwdAddr & ~static_cast<uintptr_t>(0xFFFU);
    EXPECT_EQ(DecodeAdrpAdd(pairFwdAddr), std::optional<uintptr_t>{fwdPcPage + 5U * 4096U + 0x348U});

    // ADRP X16, -3 pages: imm21 = (-3) & 0x1FFFFF = 0x1FFFFD -> immlo = 1, immhi = 0x7FFFF
    const uint32_t adrpMinus3 = 0x90000000U | (1U << 29U) | (0x7FFFFU << 5U) | 16U;
    // ADD X16, X16, #0x2, LSL #12 (+0x2000): sh = 1, imm12 = 2, Rn = 16, Rd = 16
    const uint32_t addShifted = 0x91000000U | (1U << 22U) | (2U << 10U) | (16U << 5U) | 16U;
    const std::array<uint32_t, 2> pairBackward = {adrpMinus3, addShifted};
    const uintptr_t pairBwdAddr = reinterpret_cast<uintptr_t>(pairBackward.data());
    const uintptr_t bwdPcPage = pairBwdAddr & ~static_cast<uintptr_t>(0xFFFU);
    EXPECT_EQ(DecodeAdrpAdd(pairBwdAddr), std::optional<uintptr_t>{bwdPcPage - 3U * 4096U + 0x2000U});

    // 寄存器不匹配（ADRP 写入 X8，ADD 却读取 X9）必须返回 nullopt
    const uint32_t addWrongRn = 0x91000000U | (0x10U << 10U) | (9U << 5U) | 0U;
    const std::array<uint32_t, 2> pairMismatch = {adrpPlus5, addWrongRn};
    EXPECT_FALSE(DecodeAdrpAdd(reinterpret_cast<uintptr_t>(pairMismatch.data())).has_value());
}

} // namespace
