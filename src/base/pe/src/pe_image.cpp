#include <gp/base/core/error.h>
#include <gp/base/pe/pe_image.h>

#include <algorithm>
#include <cstring>

namespace gp::base::pe
{

namespace
{

constexpr uint16_t kMaxReasonableSections = 96U;
constexpr uint32_t kMaxExportCount = 262144U;
constexpr uint32_t kMaxImportDescriptors = 4096U;
constexpr uint32_t kMaxImportsPerModule = 131072U;
constexpr uint32_t kMaxDebugEntries = 64U;
constexpr uint32_t kRsdsSignature = 0x53445352U; // 'SDSR' ("RSDS")
constexpr size_t kRsdsFixedHeaderBytes = sizeof(uint32_t) + sizeof(GUID) + sizeof(uint32_t);

constexpr bool IsSubRangeValid(uint64_t offset, uint64_t size, uint64_t limit) noexcept
{
    return offset <= limit && size <= (limit - offset);
}

bool IsPageReadableProtect(DWORD protect) noexcept
{
    if ((protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0U)
    {
        return false;
    }
    const DWORD baseProtect = protect & 0xFFU;
    return baseProtect == PAGE_READONLY || baseProtect == PAGE_READWRITE || baseProtect == PAGE_WRITECOPY ||
           baseProtect == PAGE_EXECUTE_READ || baseProtect == PAGE_EXECUTE_READWRITE ||
           baseProtect == PAGE_EXECUTE_WRITECOPY;
}

std::string ExtractBasenameUtf8(std::string_view rawPath) noexcept
{
    const size_t sepPos = rawPath.find_last_of("\\/");
    const std::string_view baseName = (sepPos == std::string_view::npos) ? rawPath : rawPath.substr(sepPos + 1U);
    return std::string(baseName);
}

} // namespace

gp::Result<PeImage> PeImage::FromModule(HMODULE module) noexcept
{
    const uintptr_t rawAddr = reinterpret_cast<uintptr_t>(module);
    // 有效已加载模块基址必须非空且按 64KB 分配粒度对齐（同时排除低位带标记的 DATAFILE 伪句柄）
    if (rawAddr == 0U || (rawAddr & 0xFFFFU) != 0U)
    {
        return gp::Fail(E_INVALIDARG);
    }

    const auto* base = reinterpret_cast<const std::byte*>(module);
    return ParseMappedImage(base, 0ULL, true, {}, {}, {});
}

gp::Result<PeImage> PeImage::FromFile(std::wstring_view path) noexcept
{
    if (path.empty() || path.find(L'\0') != std::wstring_view::npos)
    {
        return gp::Fail(E_INVALIDARG);
    }

    try
    {
        const std::wstring pathStr(path);
        constexpr DWORD kShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        HANDLE rawFile = ::CreateFileW(pathStr.c_str(), GENERIC_READ, kShare, nullptr, OPEN_EXISTING,
                                       FILE_ATTRIBUTE_NORMAL, nullptr);
        if (rawFile == INVALID_HANDLE_VALUE || rawFile == nullptr)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }
        wil::unique_handle file(rawFile);

        // 优先使用 SEC_IMAGE_NO_EXECUTE 按 RVA 展开节表且不触发映像加载回调或赋予可执行权限
        constexpr DWORD kNoExecMap = PAGE_READONLY | SEC_IMAGE_NO_EXECUTE;
        HANDLE rawMapping = ::CreateFileMappingW(file.get(), nullptr, kNoExecMap, 0U, 0U, nullptr);
        if (rawMapping == nullptr && ::GetLastError() == ERROR_INVALID_PARAMETER)
        {
            rawMapping = ::CreateFileMappingW(file.get(), nullptr, PAGE_READONLY | SEC_IMAGE, 0U, 0U, nullptr);
        }
        if (rawMapping == nullptr)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }
        wil::unique_handle mapping(rawMapping);

        const void* rawView = ::MapViewOfFile(mapping.get(), FILE_MAP_READ, 0U, 0U, 0U);
        if (rawView == nullptr)
        {
            return gp::Fail(gp::base::core::HResultFromLastError());
        }
        wil::unique_mapview_ptr<const void> view(rawView);

        const auto* base = static_cast<const std::byte*>(rawView);
        return ParseMappedImage(base, 0ULL, true, std::move(file), std::move(mapping), std::move(view));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

gp::Result<PeImage> PeImage::FromMemory(std::span<const std::byte> mappedBytes) noexcept
{
    if (mappedBytes.data() == nullptr || mappedBytes.size() < sizeof(IMAGE_DOS_HEADER))
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
    }

    return ParseMappedImage(mappedBytes.data(), static_cast<uint64_t>(mappedBytes.size()), false, {}, {}, {});
}

gp::Result<PeImage> PeImage::ParseMappedImage(const std::byte* base, uint64_t maxAvailableBytes,
                                              bool queryVirtualMemory, wil::unique_handle fileHandle,
                                              wil::unique_handle mappingHandle,
                                              wil::unique_mapview_ptr<const void> mappedView) noexcept
{
    if (base == nullptr)
    {
        return gp::Fail(E_INVALIDARG);
    }

    uint64_t initialReadableBytes = maxAvailableBytes;
    if (queryVirtualMemory)
    {
        MEMORY_BASIC_INFORMATION firstRegion = {};
        if (::VirtualQuery(base, &firstRegion, sizeof(firstRegion)) == 0U)
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
        }
        if (firstRegion.AllocationBase != base || firstRegion.State != MEM_COMMIT ||
            !IsPageReadableProtect(firstRegion.Protect))
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
        }
        const auto* regionStart = static_cast<const std::byte*>(firstRegion.BaseAddress);
        const uint64_t leadOffset = static_cast<uint64_t>(base - regionStart);
        if (firstRegion.RegionSize <= leadOffset)
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
        }
        initialReadableBytes = static_cast<uint64_t>(firstRegion.RegionSize) - leadOffset;
    }

    if (!IsSubRangeValid(0ULL, sizeof(IMAGE_DOS_HEADER), initialReadableBytes))
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
    }

    IMAGE_DOS_HEADER dosHeader = {};
    std::memcpy(&dosHeader, base, sizeof(dosHeader));
    if (dosHeader.e_magic != IMAGE_DOS_SIGNATURE || dosHeader.e_lfanew < static_cast<LONG>(sizeof(IMAGE_DOS_HEADER)))
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
    }

    const uint64_t ntOffset = static_cast<uint64_t>(dosHeader.e_lfanew);
    constexpr uint64_t kNtPrefixBytes = sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) + sizeof(WORD);
    if (!IsSubRangeValid(ntOffset, kNtPrefixBytes, initialReadableBytes))
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
    }

    DWORD ntSignature = 0U;
    std::memcpy(&ntSignature, base + ntOffset, sizeof(ntSignature));
    if (ntSignature != IMAGE_NT_SIGNATURE)
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
    }

    IMAGE_FILE_HEADER fileHeader = {};
    std::memcpy(&fileHeader, base + ntOffset + sizeof(DWORD), sizeof(fileHeader));
    if (fileHeader.NumberOfSections > kMaxReasonableSections)
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
    }

    const uint64_t optOffset = ntOffset + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER);
    if (!IsSubRangeValid(optOffset, fileHeader.SizeOfOptionalHeader, initialReadableBytes))
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
    }

    WORD optMagic = 0U;
    std::memcpy(&optMagic, base + optOffset, sizeof(optMagic));

    bool is64Bit = false;
    uint32_t sizeOfImage = 0U;
    uint32_t sizeOfHeaders = 0U;
    IMAGE_DATA_DIRECTORY dirs[IMAGE_NUMBEROF_DIRECTORY_ENTRIES] = {};

    if (optMagic == IMAGE_NT_OPTIONAL_HDR64_MAGIC)
    {
        constexpr size_t kMinOpt64 = offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory);
        if (fileHeader.SizeOfOptionalHeader < kMinOpt64)
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
        }

        IMAGE_OPTIONAL_HEADER64 opt64 = {};
        const size_t copyLen = (std::min)(sizeof(opt64), static_cast<size_t>(fileHeader.SizeOfOptionalHeader));
        std::memcpy(&opt64, base + optOffset, copyLen);

        is64Bit = true;
        sizeOfImage = opt64.SizeOfImage;
        sizeOfHeaders = opt64.SizeOfHeaders;

        const size_t maxDirsBySize = (fileHeader.SizeOfOptionalHeader - kMinOpt64) / sizeof(IMAGE_DATA_DIRECTORY);
        const size_t validDirs = (std::min)({static_cast<size_t>(opt64.NumberOfRvaAndSizes),
                                             static_cast<size_t>(IMAGE_NUMBEROF_DIRECTORY_ENTRIES), maxDirsBySize});
        for (size_t i = 0U; i < validDirs; ++i)
        {
            dirs[i] = opt64.DataDirectory[i];
        }
    }
    else if (optMagic == IMAGE_NT_OPTIONAL_HDR32_MAGIC)
    {
        constexpr size_t kMinOpt32 = offsetof(IMAGE_OPTIONAL_HEADER32, DataDirectory);
        if (fileHeader.SizeOfOptionalHeader < kMinOpt32)
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
        }

        IMAGE_OPTIONAL_HEADER32 opt32 = {};
        const size_t copyLen = (std::min)(sizeof(opt32), static_cast<size_t>(fileHeader.SizeOfOptionalHeader));
        std::memcpy(&opt32, base + optOffset, copyLen);

        is64Bit = false;
        sizeOfImage = opt32.SizeOfImage;
        sizeOfHeaders = opt32.SizeOfHeaders;

        const size_t maxDirsBySize = (fileHeader.SizeOfOptionalHeader - kMinOpt32) / sizeof(IMAGE_DATA_DIRECTORY);
        const size_t validDirs = (std::min)({static_cast<size_t>(opt32.NumberOfRvaAndSizes),
                                             static_cast<size_t>(IMAGE_NUMBEROF_DIRECTORY_ENTRIES), maxDirsBySize});
        for (size_t i = 0U; i < validDirs; ++i)
        {
            dirs[i] = opt32.DataDirectory[i];
        }
    }
    else
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
    }

    const uint64_t sectionTableOffset = optOffset + static_cast<uint64_t>(fileHeader.SizeOfOptionalHeader);
    const uint64_t secCount = fileHeader.NumberOfSections;
    const uint64_t sectionTableBytes = secCount * sizeof(IMAGE_SECTION_HEADER);
    if (sizeOfImage == 0U || sizeOfHeaders > sizeOfImage ||
        !IsSubRangeValid(sectionTableOffset, sectionTableBytes, sizeOfImage))
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
    }

    if (!queryVirtualMemory && static_cast<uint64_t>(sizeOfImage) > maxAvailableBytes)
    {
        return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
    }

    try
    {
        PeImage image;
        image.m_file = std::move(fileHandle);
        image.m_mapping = std::move(mappingHandle);
        image.m_ownedView = std::move(mappedView);
        image.m_base = base;
        image.m_mappedLimit = static_cast<uint64_t>(sizeOfImage);
        image.m_is64Bit = is64Bit;
        image.m_rawMachine = fileHeader.Machine;
        image.m_machine = fileHeader.Machine;
        image.m_timeDateStamp = fileHeader.TimeDateStamp;
        image.m_sizeOfImage = sizeOfImage;

        const auto& expDir = dirs[IMAGE_DIRECTORY_ENTRY_EXPORT];
        const auto& impDir = dirs[IMAGE_DIRECTORY_ENTRY_IMPORT];
        const auto& dbgDir = dirs[IMAGE_DIRECTORY_ENTRY_DEBUG];
        const auto& cfgDir = dirs[IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG];
        image.m_exportDir = {expDir.VirtualAddress, expDir.Size};
        image.m_importDir = {impDir.VirtualAddress, impDir.Size};
        image.m_debugDir = {dbgDir.VirtualAddress, dbgDir.Size};
        image.m_loadConfigDir = {cfgDir.VirtualAddress, cfgDir.Size};

        if (!queryVirtualMemory)
        {
            image.m_readableIntervals.push_back({0ULL, static_cast<uint64_t>(sizeOfImage)});
        }
        else
        {
            uint64_t cursor = 0ULL;
            while (cursor < static_cast<uint64_t>(sizeOfImage))
            {
                MEMORY_BASIC_INFORMATION mbi = {};
                if (::VirtualQuery(base + cursor, &mbi, sizeof(mbi)) == 0U || mbi.AllocationBase != base)
                {
                    break;
                }

                const auto* regStart = static_cast<const std::byte*>(mbi.BaseAddress);
                const uint64_t regEndOffset = static_cast<uint64_t>(regStart - base) + mbi.RegionSize;
                if (regEndOffset <= cursor)
                {
                    break;
                }

                const uint64_t clampedEnd = (std::min)(regEndOffset, static_cast<uint64_t>(sizeOfImage));
                if (mbi.State == MEM_COMMIT && IsPageReadableProtect(mbi.Protect))
                {
                    if (!image.m_readableIntervals.empty() && image.m_readableIntervals.back().endRva == cursor)
                    {
                        image.m_readableIntervals.back().endRva = clampedEnd;
                    }
                    else
                    {
                        image.m_readableIntervals.push_back({cursor, clampedEnd});
                    }
                }
                cursor = clampedEnd;
            }
        }

        if (!image.IsRangeReadable(0ULL, sectionTableOffset + sectionTableBytes))
        {
            return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
        }

        image.m_sections.reserve(fileHeader.NumberOfSections);
        for (uint16_t idx = 0U; idx < fileHeader.NumberOfSections; ++idx)
        {
            IMAGE_SECTION_HEADER rawSec = {};
            const uint64_t entryOffset = sectionTableOffset + static_cast<uint64_t>(idx) * sizeof(IMAGE_SECTION_HEADER);
            std::memcpy(&rawSec, base + entryOffset, sizeof(rawSec));

            const uint32_t spanSize = rawSec.Misc.VirtualSize != 0U ? rawSec.Misc.VirtualSize : rawSec.SizeOfRawData;
            if (!IsSubRangeValid(rawSec.VirtualAddress, spanSize, sizeOfImage))
            {
                return gp::Fail(HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT));
            }

            size_t nameLen = 0U;
            while (nameLen < IMAGE_SIZEOF_SHORT_NAME && rawSec.Name[nameLen] != 0U)
            {
                ++nameLen;
            }

            PeSection sec;
            sec.name.assign(reinterpret_cast<const char*>(rawSec.Name), nameLen);
            sec.virtualAddress = rawSec.VirtualAddress;
            sec.virtualSize = spanSize;
            sec.rawDataOffset = rawSec.PointerToRawData;
            sec.rawDataSize = rawSec.SizeOfRawData;
            sec.characteristics = rawSec.Characteristics;
            image.m_sections.push_back(std::move(sec));
        }

        // 识别 ARM64EC：Win11 ARM64EC 映像 COFF 头标记为 AMD64，并在 LoadConfig64 中携带非零 CHPEMetadataPointer
        if (image.m_is64Bit && image.m_rawMachine == IMAGE_FILE_MACHINE_AMD64 && image.m_loadConfigDir.rva != 0U)
        {
            constexpr size_t kChpeFieldOffset = offsetof(IMAGE_LOAD_CONFIG_DIRECTORY64, CHPEMetadataPointer);
            if (image.m_loadConfigDir.size >= (kChpeFieldOffset + sizeof(ULONGLONG)))
            {
                const uint64_t chpeRva = static_cast<uint64_t>(image.m_loadConfigDir.rva) + kChpeFieldOffset;
                if (image.IsRangeReadable(chpeRva, sizeof(ULONGLONG)))
                {
                    ULONGLONG chpePtr = 0ULL;
                    std::memcpy(&chpePtr, base + chpeRva, sizeof(chpePtr));
                    if (chpePtr != 0ULL)
                    {
                        image.m_machine = IMAGE_FILE_MACHINE_ARM64EC;
                    }
                }
            }
        }

        return gp::Ok(std::move(image));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

bool PeImage::IsRangeReadable(uint64_t rva, uint64_t size) const noexcept
{
    if (m_base == nullptr || !IsSubRangeValid(rva, size, m_mappedLimit))
    {
        return false;
    }

    const uint64_t endRva = rva + size;
    for (const auto& interval : m_readableIntervals)
    {
        if (rva >= interval.beginRva && endRva <= interval.endRva)
        {
            return true;
        }
    }
    return false;
}

std::optional<std::span<const std::byte>> PeImage::Slice(uint32_t rva, size_t size) const noexcept
{
    if (!IsRangeReadable(static_cast<uint64_t>(rva), static_cast<uint64_t>(size)))
    {
        return std::nullopt;
    }
    return std::span<const std::byte>(m_base + rva, size);
}

std::optional<std::string_view> PeImage::ReadAsciiZ(uint32_t rva, size_t maxChars) const noexcept
{
    if (m_base == nullptr || rva >= m_mappedLimit)
    {
        return std::nullopt;
    }

    for (const auto& interval : m_readableIntervals)
    {
        if (rva >= interval.beginRva && rva < interval.endRva)
        {
            const uint64_t availBytes = interval.endRva - static_cast<uint64_t>(rva);
            const size_t scanLimit = static_cast<size_t>((std::min)(availBytes, static_cast<uint64_t>(maxChars + 1U)));
            const auto* strStart = reinterpret_cast<const char*>(m_base + rva);
            const void* nulPos = std::memchr(strStart, '\0', scanLimit);
            if (nulPos == nullptr)
            {
                return std::nullopt;
            }
            const size_t len = static_cast<size_t>(static_cast<const char*>(nulPos) - strStart);
            return std::string_view(strStart, len);
        }
    }

    return std::nullopt;
}

std::optional<PeSection> PeImage::FindSection(std::string_view name) const noexcept
{
    for (const auto& sec : m_sections)
    {
        if (sec.name == name)
        {
            return sec;
        }
    }
    return std::nullopt;
}

std::vector<PeExecutableRange> PeImage::ExecutableRanges() const noexcept
{
    std::vector<PeExecutableRange> ranges;
    if (!IsValid())
    {
        return ranges;
    }

    try
    {
        for (const auto& sec : m_sections)
        {
            if (!sec.IsExecutable() || sec.virtualSize == 0U)
            {
                continue;
            }

            // 将节的虚拟范围与实际已提交可读内存区间求交集，避免尾页未提交时读取越界
            const uint64_t secBegin = sec.virtualAddress;
            const uint64_t secEnd = secBegin + sec.virtualSize;
            for (const auto& interval : m_readableIntervals)
            {
                const uint64_t overlapBegin = (std::max)(secBegin, interval.beginRva);
                const uint64_t overlapEnd = (std::min)(secEnd, interval.endRva);
                if (overlapBegin < overlapEnd)
                {
                    const uint32_t rva = static_cast<uint32_t>(overlapBegin);
                    const uint32_t len = static_cast<uint32_t>(overlapEnd - overlapBegin);
                    ranges.push_back({rva, len, std::span<const std::byte>(m_base + rva, len)});
                }
            }
        }
    }
    catch (...)
    {
        ranges.clear();
    }
    return ranges;
}

bool PeImage::IsExecutableRva(uint32_t rva) const noexcept
{
    for (const auto& sec : m_sections)
    {
        if (sec.IsExecutable() && rva >= sec.virtualAddress && (rva - sec.virtualAddress) < sec.virtualSize)
        {
            return IsRangeReadable(rva, 1ULL);
        }
    }
    return false;
}

std::optional<uint32_t> PeImage::FindExport(std::string_view name) const noexcept
{
    if (!IsValid() || name.empty() || m_exportDir.rva == 0U || m_exportDir.size < sizeof(IMAGE_EXPORT_DIRECTORY))
    {
        return std::nullopt;
    }
    if (!IsRangeReadable(m_exportDir.rva, sizeof(IMAGE_EXPORT_DIRECTORY)))
    {
        return std::nullopt;
    }

    IMAGE_EXPORT_DIRECTORY expDir = {};
    std::memcpy(&expDir, m_base + m_exportDir.rva, sizeof(expDir));

    if (expDir.NumberOfFunctions == 0U || expDir.NumberOfNames == 0U || expDir.NumberOfFunctions > kMaxExportCount ||
        expDir.NumberOfNames > kMaxExportCount)
    {
        return std::nullopt;
    }

    const uint64_t funcsBytes = static_cast<uint64_t>(expDir.NumberOfFunctions) * sizeof(uint32_t);
    const uint64_t namesBytes = static_cast<uint64_t>(expDir.NumberOfNames) * sizeof(uint32_t);
    const uint64_t ordsBytes = static_cast<uint64_t>(expDir.NumberOfNames) * sizeof(uint16_t);
    if (!IsRangeReadable(expDir.AddressOfFunctions, funcsBytes) ||
        !IsRangeReadable(expDir.AddressOfNames, namesBytes) ||
        !IsRangeReadable(expDir.AddressOfNameOrdinals, ordsBytes))
    {
        return std::nullopt;
    }

    const uint64_t exportDirBegin = m_exportDir.rva;
    const uint64_t exportDirEnd = exportDirBegin + m_exportDir.size;

    // 导出名称表在规范 PE 中按字典序排列，但畸形或加壳 PE 未必有序；线性扫描同时保证正确性与抗畸形能力
    for (uint32_t i = 0U; i < expDir.NumberOfNames; ++i)
    {
        uint32_t nameRva = 0U;
        std::memcpy(&nameRva, m_base + expDir.AddressOfNames + i * sizeof(uint32_t), sizeof(nameRva));

        const auto exportName = ReadAsciiZ(nameRva, 2048U);
        if (!exportName.has_value() || *exportName != name)
        {
            continue;
        }

        uint16_t funcIndex = 0U;
        std::memcpy(&funcIndex, m_base + expDir.AddressOfNameOrdinals + i * sizeof(uint16_t), sizeof(funcIndex));
        if (funcIndex >= expDir.NumberOfFunctions)
        {
            return std::nullopt;
        }

        uint32_t funcRva = 0U;
        std::memcpy(&funcRva, m_base + expDir.AddressOfFunctions + funcIndex * sizeof(uint32_t), sizeof(funcRva));
        if (funcRva == 0U || funcRva >= m_sizeOfImage)
        {
            return std::nullopt;
        }

        // 若目标 RVA 位于导出目录自身范围内，说明是转发器字符串（如 NTDLL.RtlAllocateHeap）而非本模块代码地址
        if (funcRva >= exportDirBegin && funcRva < exportDirEnd)
        {
            return std::nullopt;
        }
        return funcRva;
    }

    return std::nullopt;
}

std::optional<uint32_t> PeImage::FindExportByOrdinal(uint16_t ordinal) const noexcept
{
    if (!IsValid() || m_exportDir.rva == 0U || m_exportDir.size < sizeof(IMAGE_EXPORT_DIRECTORY))
    {
        return std::nullopt;
    }
    if (!IsRangeReadable(m_exportDir.rva, sizeof(IMAGE_EXPORT_DIRECTORY)))
    {
        return std::nullopt;
    }

    IMAGE_EXPORT_DIRECTORY expDir = {};
    std::memcpy(&expDir, m_base + m_exportDir.rva, sizeof(expDir));

    if (expDir.NumberOfFunctions == 0U || expDir.NumberOfFunctions > kMaxExportCount || ordinal < expDir.Base)
    {
        return std::nullopt;
    }

    const uint32_t funcIndex = static_cast<uint32_t>(ordinal) - expDir.Base;
    if (funcIndex >= expDir.NumberOfFunctions)
    {
        return std::nullopt;
    }

    const uint64_t funcsBytes = static_cast<uint64_t>(expDir.NumberOfFunctions) * sizeof(uint32_t);
    if (!IsRangeReadable(expDir.AddressOfFunctions, funcsBytes))
    {
        return std::nullopt;
    }

    uint32_t funcRva = 0U;
    std::memcpy(&funcRva, m_base + expDir.AddressOfFunctions + funcIndex * sizeof(uint32_t), sizeof(funcRva));
    if (funcRva == 0U || funcRva >= m_sizeOfImage)
    {
        return std::nullopt;
    }

    const uint64_t exportDirBegin = m_exportDir.rva;
    const uint64_t exportDirEnd = exportDirBegin + m_exportDir.size;
    if (funcRva >= exportDirBegin && funcRva < exportDirEnd)
    {
        return std::nullopt;
    }

    return funcRva;
}

HRESULT PeImage::ForEachImportRaw(ImportVisitor visitor, void* context) const noexcept
{
    if (!IsValid())
    {
        return E_HANDLE;
    }
    if (visitor == nullptr)
    {
        return E_INVALIDARG;
    }
    if (m_importDir.rva == 0U || m_importDir.size == 0U)
    {
        return S_OK;
    }

    const size_t thunkBytes = m_is64Bit ? sizeof(IMAGE_THUNK_DATA64) : sizeof(IMAGE_THUNK_DATA32);

    for (uint32_t descIdx = 0U; descIdx < kMaxImportDescriptors; ++descIdx)
    {
        const uint64_t descRva =
            static_cast<uint64_t>(m_importDir.rva) + static_cast<uint64_t>(descIdx) * sizeof(IMAGE_IMPORT_DESCRIPTOR);
        if (!IsRangeReadable(descRva, sizeof(IMAGE_IMPORT_DESCRIPTOR)))
        {
            return HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT);
        }

        IMAGE_IMPORT_DESCRIPTOR desc = {};
        std::memcpy(&desc, m_base + descRva, sizeof(desc));

        if (desc.OriginalFirstThunk == 0U && desc.Name == 0U && desc.FirstThunk == 0U)
        {
            return S_OK;
        }
        if (desc.Name == 0U || desc.FirstThunk == 0U)
        {
            return HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT);
        }

        const auto dllName = ReadAsciiZ(desc.Name, 512U);
        if (!dllName.has_value() || dllName->empty())
        {
            return HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT);
        }

        const uint32_t lookupBaseRva = (desc.OriginalFirstThunk != 0U) ? desc.OriginalFirstThunk : desc.FirstThunk;

        for (uint32_t thunkIdx = 0U; thunkIdx < kMaxImportsPerModule; ++thunkIdx)
        {
            const uint64_t lookupRva = static_cast<uint64_t>(lookupBaseRva) + thunkIdx * thunkBytes;
            const uint64_t iatSlotRva = static_cast<uint64_t>(desc.FirstThunk) + thunkIdx * thunkBytes;
            if (!IsRangeReadable(lookupRva, thunkBytes) || !IsRangeReadable(iatSlotRva, thunkBytes))
            {
                return HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT);
            }

            uint64_t rawThunk = 0ULL;
            bool isOrdinal = false;
            if (m_is64Bit)
            {
                uint64_t thunk64 = 0ULL;
                std::memcpy(&thunk64, m_base + lookupRva, sizeof(thunk64));
                if (thunk64 == 0ULL)
                {
                    break;
                }
                isOrdinal = (thunk64 & IMAGE_ORDINAL_FLAG64) != 0ULL;
                rawThunk = thunk64;
            }
            else
            {
                uint32_t thunk32 = 0U;
                std::memcpy(&thunk32, m_base + lookupRva, sizeof(thunk32));
                if (thunk32 == 0U)
                {
                    break;
                }
                isOrdinal = (thunk32 & IMAGE_ORDINAL_FLAG32) != 0U;
                rawThunk = thunk32;
            }

            ImportedSymbol sym = {};
            if (isOrdinal)
            {
                sym.ordinal = static_cast<uint16_t>(rawThunk & 0xFFFFULL);
                sym.isByOrdinal = true;
            }
            else
            {
                const uint64_t byNameRva = rawThunk & 0x7FFFFFFFULL;
                if (!IsRangeReadable(byNameRva, sizeof(WORD) + 1ULL))
                {
                    return HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT);
                }

                WORD hint = 0U;
                std::memcpy(&hint, m_base + byNameRva, sizeof(hint));
                const auto funcName = ReadAsciiZ(static_cast<uint32_t>(byNameRva + sizeof(WORD)), 2048U);
                if (!funcName.has_value() || funcName->empty())
                {
                    return HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT);
                }

                sym.name = *funcName;
                sym.ordinal = hint;
                sym.isByOrdinal = false;
            }

            const uintptr_t iatSlotAddr = reinterpret_cast<uintptr_t>(m_base + iatSlotRva);
            if (!visitor(context, *dllName, sym, iatSlotAddr))
            {
                return S_OK;
            }
        }
    }

    return HRESULT_FROM_WIN32(ERROR_BAD_EXE_FORMAT);
}

std::optional<CodeViewInfo> PeImage::CodeView() const noexcept
{
    if (!IsValid() || m_debugDir.rva == 0U || m_debugDir.size < sizeof(IMAGE_DEBUG_DIRECTORY))
    {
        return std::nullopt;
    }

    const size_t rawCount = static_cast<size_t>(m_debugDir.size / sizeof(IMAGE_DEBUG_DIRECTORY));
    const size_t entryCount = (std::min)(rawCount, static_cast<size_t>(kMaxDebugEntries));
    if (!IsRangeReadable(m_debugDir.rva, entryCount * sizeof(IMAGE_DEBUG_DIRECTORY)))
    {
        return std::nullopt;
    }

    for (size_t idx = 0U; idx < entryCount; ++idx)
    {
        IMAGE_DEBUG_DIRECTORY dbgEntry = {};
        const uint64_t entryRva = static_cast<uint64_t>(m_debugDir.rva) + idx * sizeof(IMAGE_DEBUG_DIRECTORY);
        std::memcpy(&dbgEntry, m_base + entryRva, sizeof(dbgEntry));

        if (dbgEntry.Type != IMAGE_DEBUG_TYPE_CODEVIEW)
        {
            continue;
        }
        if (dbgEntry.AddressOfRawData == 0U || dbgEntry.SizeOfData <= kRsdsFixedHeaderBytes)
        {
            continue;
        }
        if (!IsRangeReadable(dbgEntry.AddressOfRawData, dbgEntry.SizeOfData))
        {
            return std::nullopt;
        }

        const std::byte* cvPtr = m_base + dbgEntry.AddressOfRawData;
        uint32_t cvSig = 0U;
        std::memcpy(&cvSig, cvPtr, sizeof(cvSig));
        if (cvSig != kRsdsSignature)
        {
            continue;
        }

        GUID guid = {};
        uint32_t age = 0U;
        std::memcpy(&guid, cvPtr + sizeof(uint32_t), sizeof(guid));
        std::memcpy(&age, cvPtr + sizeof(uint32_t) + sizeof(GUID), sizeof(age));

        const size_t maxNameField = static_cast<size_t>(dbgEntry.SizeOfData) - kRsdsFixedHeaderBytes;
        const auto* rawNameStart = reinterpret_cast<const char*>(cvPtr + kRsdsFixedHeaderBytes);
        const void* nulPos = std::memchr(rawNameStart, '\0', maxNameField);
        if (nulPos == nullptr)
        {
            return std::nullopt;
        }

        const size_t rawLen = static_cast<size_t>(static_cast<const char*>(nulPos) - rawNameStart);
        if (rawLen == 0U)
        {
            return std::nullopt;
        }

        try
        {
            std::string cleanPdbName = ExtractBasenameUtf8(std::string_view(rawNameStart, rawLen));
            if (cleanPdbName.empty())
            {
                return std::nullopt;
            }
            return CodeViewInfo{std::move(cleanPdbName), guid, age};
        }
        catch (...)
        {
            return std::nullopt;
        }
    }

    return std::nullopt;
}

} // namespace gp::base::pe
