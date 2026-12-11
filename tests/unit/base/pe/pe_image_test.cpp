#include <gp/base/os/module.h>
#include <gp/base/pe/pe_image.h>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using gp::base::os::GetCurrentModule;
using gp::base::os::GetModulePath;
using gp::base::pe::ImportedSymbol;
using gp::base::pe::PeImage;

// 构造一份最小合法的 64 位 RVA 展开 PE 映像字节缓冲区（总跨度 0x3000：头 + .text + .rdata）
std::vector<std::byte> BuildMinimalValidPe64Image(bool enableArm64EcChpe = false)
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
    nt.FileHeader.TimeDateStamp = 0x65432100U;
    nt.FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    nt.FileHeader.Characteristics = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_DLL;

    nt.OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
    nt.OptionalHeader.SizeOfImage = kImageSize;
    nt.OptionalHeader.SizeOfHeaders = 0x400U;
    nt.OptionalHeader.SectionAlignment = 0x1000U;
    nt.OptionalHeader.FileAlignment = 0x200U;
    nt.OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;

    // 在 .rdata (0x2000) 内布置导出表、RSDS 调试目录和可选的 LoadConfig64
    nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT] = {0x2000U, 0x100U};
    nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG] = {0x2200U, sizeof(IMAGE_DEBUG_DIRECTORY)};
    if (enableArm64EcChpe)
    {
        nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG] = {
            0x2400U, static_cast<DWORD>(sizeof(IMAGE_LOAD_CONFIG_DIRECTORY64))};
    }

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

    // .text 填充一条简单 ret 指令 (0xC3) 在 RVA 0x1050
    raw[0x1050] = 0xC3U;

    // .rdata 0x2000：布置 1 个导出函数 "TestExport" (Ordinal = 5 -> RVA = 0x1050)
    IMAGE_EXPORT_DIRECTORY exp = {};
    exp.Base = 5U;
    exp.NumberOfFunctions = 1U;
    exp.NumberOfNames = 1U;
    exp.AddressOfFunctions = 0x2040U;
    exp.AddressOfNames = 0x2044U;
    exp.AddressOfNameOrdinals = 0x2048U;
    std::memcpy(raw + 0x2000U, &exp, sizeof(exp));

    const uint32_t exportFuncRva = 0x1050U;
    const uint32_t exportNameRva = 0x2050U;
    const uint16_t exportNameOrd = 0U;
    std::memcpy(raw + 0x2040U, &exportFuncRva, sizeof(exportFuncRva));
    std::memcpy(raw + 0x2044U, &exportNameRva, sizeof(exportNameRva));
    std::memcpy(raw + 0x2048U, &exportNameOrd, sizeof(exportNameOrd));
    constexpr std::string_view kExportName = "TestExport";
    std::memcpy(raw + 0x2050U, kExportName.data(), kExportName.size() + 1U);

    // .rdata 0x2200：布置 RSDS 调试目录项，指向 0x2240
    IMAGE_DEBUG_DIRECTORY dbg = {};
    dbg.Type = IMAGE_DEBUG_TYPE_CODEVIEW;
    dbg.AddressOfRawData = 0x2240U;
    constexpr std::string_view kPdbPath = "D:\\build\\synthetic\\Sample.pdb";
    dbg.SizeOfData = static_cast<DWORD>(24U + kPdbPath.size() + 1U);
    std::memcpy(raw + 0x2200U, &dbg, sizeof(dbg));

    const uint32_t rsdsSig = 0x53445352U;
    const GUID pdbGuid = {0xAABBCCDD, 0x1122, 0x3344, {0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC}};
    const uint32_t pdbAge = 2U;
    std::memcpy(raw + 0x2240U, &rsdsSig, sizeof(rsdsSig));
    std::memcpy(raw + 0x2244U, &pdbGuid, sizeof(pdbGuid));
    std::memcpy(raw + 0x2254U, &pdbAge, sizeof(pdbAge));
    std::memcpy(raw + 0x2258U, kPdbPath.data(), kPdbPath.size() + 1U);

    if (enableArm64EcChpe)
    {
        IMAGE_LOAD_CONFIG_DIRECTORY64 loadCfg = {};
        loadCfg.Size = sizeof(loadCfg);
        loadCfg.CHPEMetadataPointer = 0x140002800ULL;
        std::memcpy(raw + 0x2400U, &loadCfg, sizeof(loadCfg));
    }

    return buf;
}

TEST(PeImageTest, FromModuleSelfAndFromFileKernel32MatchExportsAndCodeView)
{
    // 1. 解析测试进程自身模块
    const HMODULE selfModule = GetCurrentModule();
    auto selfRes = PeImage::FromModule(selfModule);
    ASSERT_TRUE(selfRes.Ok());
    const PeImage& selfImg = selfRes.Value();

    EXPECT_TRUE(selfImg.IsValid());
    const uint16_t selfMachine = selfImg.Machine();
    EXPECT_TRUE(selfMachine == IMAGE_FILE_MACHINE_AMD64 || selfMachine == IMAGE_FILE_MACHINE_ARM64 ||
                selfMachine == IMAGE_FILE_MACHINE_ARM64EC);
    EXPECT_GT(selfImg.SizeOfImage(), 0U);
    EXPECT_FALSE(selfImg.Sections().empty());

    const auto textSec = selfImg.FindSection(".text");
    ASSERT_TRUE(textSec.has_value());
    EXPECT_TRUE(textSec->IsExecutable());
    EXPECT_FALSE(selfImg.ExecutableRanges().empty());

    const auto selfCv = selfImg.CodeView();
    ASSERT_TRUE(selfCv.has_value());
    EXPECT_FALSE(selfCv->pdbName.empty());
    EXPECT_EQ(selfCv->pdbName.find('\\'), std::string::npos);
    EXPECT_GT(selfCv->age, 0U);

    // 验证导入表遍历与提前终止
    size_t importVisited = 0U;
    const HRESULT importHr =
        selfImg.ForEachImport([&](std::string_view dllName, const ImportedSymbol& sym, uintptr_t slotAddr) {
            EXPECT_FALSE(dllName.empty());
            EXPECT_NE(slotAddr, 0U);
            if (!sym.isByOrdinal)
            {
                EXPECT_FALSE(sym.name.empty());
            }
            ++importVisited;
            return importVisited < 5U;
        });
    EXPECT_TRUE(SUCCEEDED(importHr));
    EXPECT_GT(importVisited, 0U);
    EXPECT_LE(importVisited, 5U);

    // 2. 解析 kernel32.dll（FromFile 映射与当前进程已加载实例对比导出 RVA）
    const HMODULE hKernel32 = ::GetModuleHandleW(L"kernel32.dll");
    ASSERT_NE(hKernel32, nullptr);
    const auto kernel32PathRes = GetModulePath(hKernel32);
    ASSERT_TRUE(kernel32PathRes.Ok());

    auto fileImgRes = PeImage::FromFile(kernel32PathRes.Value());
    ASSERT_TRUE(fileImgRes.Ok());
    const PeImage& fileImg = fileImgRes.Value();

    auto liveImgRes = PeImage::FromModule(hKernel32);
    ASSERT_TRUE(liveImgRes.Ok());
    const PeImage& liveImg = liveImgRes.Value();

    EXPECT_EQ(fileImg.Machine(), liveImg.Machine());
    EXPECT_EQ(fileImg.TimeDateStamp(), liveImg.TimeDateStamp());
    EXPECT_EQ(fileImg.SizeOfImage(), liveImg.SizeOfImage());

    const auto k32Cv = fileImg.CodeView();
    ASSERT_TRUE(k32Cv.has_value());
    EXPECT_FALSE(k32Cv->pdbName.empty());

    const FARPROC createFileProc = ::GetProcAddress(hKernel32, "CreateFileW");
    ASSERT_NE(createFileProc, nullptr);
    const uintptr_t procAddr = reinterpret_cast<uintptr_t>(createFileProc);
    const uintptr_t modBase = reinterpret_cast<uintptr_t>(hKernel32);
    ASSERT_GE(procAddr, modBase);
    ASSERT_LT(procAddr, modBase + liveImg.SizeOfImage());
    const uint32_t expectedRva = static_cast<uint32_t>(procAddr - modBase);

    const auto fileExportRva = fileImg.FindExport("CreateFileW");
    const auto liveExportRva = liveImg.FindExport("CreateFileW");
    ASSERT_TRUE(fileExportRva.has_value());
    ASSERT_TRUE(liveExportRva.has_value());
    EXPECT_EQ(*fileExportRva, expectedRva);
    EXPECT_EQ(*liveExportRva, expectedRva);
    EXPECT_TRUE(fileImg.IsExecutableRva(*fileExportRva));

    // 转发导出项（HeapAlloc -> NTDLL.RtlAllocateHeap）不应误返回字符串 RVA
    EXPECT_FALSE(fileImg.FindExport("HeapAlloc").has_value());
}

TEST(PeImageTest, SyntheticValidAndArm64EcDetection)
{
    const auto validBuf = BuildMinimalValidPe64Image(false);
    auto imgRes = PeImage::FromMemory(validBuf);
    ASSERT_TRUE(imgRes.Ok());
    const PeImage& img = imgRes.Value();

    EXPECT_EQ(img.Machine(), IMAGE_FILE_MACHINE_AMD64);
    EXPECT_EQ(img.TimeDateStamp(), 0x65432100U);
    EXPECT_EQ(img.SizeOfImage(), 0x3000U);
    EXPECT_EQ(img.FindExport("TestExport"), std::optional<uint32_t>{0x1050U});
    EXPECT_EQ(img.FindExportByOrdinal(5U), std::optional<uint32_t>{0x1050U});
    EXPECT_FALSE(img.FindExportByOrdinal(4U).has_value());

    const auto cv = img.CodeView();
    ASSERT_TRUE(cv.has_value());
    EXPECT_EQ(cv->pdbName, "Sample.pdb");
    EXPECT_EQ(cv->age, 2U);

    // 开启 CHPEMetadataPointer 时应自动识别为 ARM64EC
    const auto arm64EcBuf = BuildMinimalValidPe64Image(true);
    auto ecRes = PeImage::FromMemory(arm64EcBuf);
    ASSERT_TRUE(ecRes.Ok());
    EXPECT_EQ(ecRes.Value().RawMachine(), IMAGE_FILE_MACHINE_AMD64);
    EXPECT_EQ(ecRes.Value().Machine(), IMAGE_FILE_MACHINE_ARM64EC);
}

TEST(PeImageTest, MalformedBuffersReturnErrorsWithoutCrashing)
{
    // 1. 空缓冲与截断的 DOS 头
    EXPECT_TRUE(PeImage::FromMemory({}).Failed());
    const std::array<std::byte, 16> tinyBuf = {};
    EXPECT_TRUE(PeImage::FromMemory(tinyBuf).Failed());

    const auto baseValid = BuildMinimalValidPe64Image(false);

    // 2. 错误的 DOS 魔数
    {
        auto badDos = baseValid;
        badDos[0] = std::byte{'X'};
        EXPECT_TRUE(PeImage::FromMemory(badDos).Failed());
    }

    // 3. 负数 e_lfanew 与越界 e_lfanew
    {
        auto negLfanew = baseValid;
        const LONG negOffset = -16;
        std::memcpy(negLfanew.data() + offsetof(IMAGE_DOS_HEADER, e_lfanew), &negOffset, sizeof(negOffset));
        EXPECT_TRUE(PeImage::FromMemory(negLfanew).Failed());

        auto hugeLfanew = baseValid;
        const LONG hugeOffset = 0x7FFF0000;
        std::memcpy(hugeLfanew.data() + offsetof(IMAGE_DOS_HEADER, e_lfanew), &hugeOffset, sizeof(hugeOffset));
        EXPECT_TRUE(PeImage::FromMemory(hugeLfanew).Failed());
    }

    // 4. 错误的 NT 签名与截断的可选头
    {
        auto badNtSig = baseValid;
        badNtSig[0x80] = std::byte{0};
        EXPECT_TRUE(PeImage::FromMemory(badNtSig).Failed());

        auto truncatedImage = std::vector<std::byte>(baseValid.begin(), baseValid.begin() + 0xA0);
        EXPECT_TRUE(PeImage::FromMemory(truncatedImage).Failed());
    }

    // 5. 越界节与 32 位加法溢出的节范围
    {
        auto outOfBoundsSec = baseValid;
        const size_t secOffset = 0x80U + sizeof(IMAGE_NT_HEADERS64);
        IMAGE_SECTION_HEADER sec = {};
        std::memcpy(&sec, outOfBoundsSec.data() + secOffset, sizeof(sec));
        sec.VirtualAddress = 0x2800U;
        sec.Misc.VirtualSize = 0x1000U; // 0x2800 + 0x1000 > SizeOfImage(0x3000)
        std::memcpy(outOfBoundsSec.data() + secOffset, &sec, sizeof(sec));
        EXPECT_TRUE(PeImage::FromMemory(outOfBoundsSec).Failed());

        auto overflowSec = baseValid;
        sec.VirtualAddress = 0xFFFFF000U;
        sec.Misc.VirtualSize = 0x2000U; // 32 位相加回绕但 64 位检查能拦截
        std::memcpy(overflowSec.data() + secOffset, &sec, sizeof(sec));
        EXPECT_TRUE(PeImage::FromMemory(overflowSec).Failed());
    }

    // 6. 畸形导出表 / 未以 NUL 结尾的 RSDS 路径 / 越界导入目录：安全返回空或错误码而不越界崩溃
    {
        auto badDirs = baseValid;
        auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(badDirs.data() + 0x80U);
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT] = {0x90000U, 0x100U};
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT] = {0x80000U, 0x40U};

        // 把 RSDS 中的 PDB 字符串全部填非零字符（抹除结尾 '\0'）
        std::memset(badDirs.data() + 0x2258U, 'A', 64U);

        auto parsed = PeImage::FromMemory(badDirs);
        ASSERT_TRUE(parsed.Ok());
        EXPECT_FALSE(parsed.Value().FindExport("TestExport").has_value());
        EXPECT_FALSE(parsed.Value().CodeView().has_value());
        const HRESULT impHr =
            parsed.Value().ForEachImport([](std::string_view, const ImportedSymbol&, uintptr_t) {});
        EXPECT_EQ(impHr, HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
    }
}

} // namespace
