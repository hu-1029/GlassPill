#include <gp/base/pe/pattern.h>

#include <cstring>
#include <optional>
#include <utility>

namespace gp::base::pe
{

namespace
{

constexpr size_t kMinRel32InstructionLen = 5U;
constexpr size_t kMaxX64InstructionLen = 15U;

constexpr bool IsAsciiWhitespace(char ch) noexcept
{
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

std::optional<uint8_t> ParseHexNibble(char ch) noexcept
{
    if (ch >= '0' && ch <= '9')
    {
        return static_cast<uint8_t>(ch - '0');
    }
    if (ch >= 'a' && ch <= 'f')
    {
        return static_cast<uint8_t>(10 + (ch - 'a'));
    }
    if (ch >= 'A' && ch <= 'F')
    {
        return static_cast<uint8_t>(10 + (ch - 'A'));
    }
    return std::nullopt;
}

bool MatchesAtOffset(const uint8_t* haystack, const uint8_t* patternBytes, const uint8_t* patternMasks,
                     size_t patternLen) noexcept
{
    for (size_t i = 0U; i < patternLen; ++i)
    {
        if ((haystack[i] & patternMasks[i]) != patternBytes[i])
        {
            return false;
        }
    }
    return true;
}

} // namespace

Pattern::Pattern(std::vector<uint8_t> bytes, std::vector<uint8_t> masks) noexcept
    : m_bytes(std::move(bytes)), m_masks(std::move(masks))
{
}

gp::Result<Pattern> ParsePattern(std::string_view patternText) noexcept
{
    try
    {
        std::vector<uint8_t> bytes;
        std::vector<uint8_t> masks;

        size_t pos = 0U;
        const size_t totalLen = patternText.size();

        while (pos < totalLen)
        {
            while (pos < totalLen && IsAsciiWhitespace(patternText[pos]))
            {
                ++pos;
            }
            if (pos >= totalLen)
            {
                break;
            }

            const size_t tokenBegin = pos;
            while (pos < totalLen && !IsAsciiWhitespace(patternText[pos]))
            {
                ++pos;
            }
            const std::string_view token = patternText.substr(tokenBegin, pos - tokenBegin);

            if (token == "?" || token == "??")
            {
                bytes.push_back(0x00U);
                masks.push_back(0x00U);
                continue;
            }

            if (token.size() != 2U)
            {
                return gp::Fail(E_INVALIDARG);
            }

            const auto hi = ParseHexNibble(token[0]);
            const auto lo = ParseHexNibble(token[1]);
            if (!hi.has_value() || !lo.has_value())
            {
                return gp::Fail(E_INVALIDARG);
            }

            bytes.push_back(static_cast<uint8_t>((*hi << 4U) | *lo));
            masks.push_back(0xFFU);
        }

        if (bytes.empty())
        {
            return gp::Fail(E_INVALIDARG);
        }

        return gp::Ok(Pattern(std::move(bytes), std::move(masks)));
    }
    catch (...)
    {
        return gp::Fail(E_OUTOFMEMORY);
    }
}

std::vector<uintptr_t> Scan(std::span<const std::byte> data, const Pattern& pattern, size_t maxResults) noexcept
{
    std::vector<uintptr_t> results;
    const size_t patLen = pattern.Size();
    if (maxResults == 0U || patLen == 0U || data.data() == nullptr || data.size() < patLen)
    {
        return results;
    }

    try
    {
        const auto* rawData = reinterpret_cast<const uint8_t*>(data.data());
        const uint8_t* patBytes = pattern.Bytes().data();
        const uint8_t* patMasks = pattern.Masks().data();
        const size_t lastStart = data.size() - patLen;

        // 定位首个非通配固定字节作为锚点，利用标准库 SIMD 优化的 memchr 快速跳过不匹配区域
        std::optional<size_t> anchorIndex;
        for (size_t i = 0U; i < patLen; ++i)
        {
            if (patMasks[i] == 0xFFU)
            {
                anchorIndex = i;
                break;
            }
        }

        if (!anchorIndex.has_value())
        {
            for (size_t pos = 0U; pos <= lastStart && results.size() < maxResults; ++pos)
            {
                results.push_back(reinterpret_cast<uintptr_t>(rawData + pos));
            }
            return results;
        }

        const size_t anchorOff = *anchorIndex;
        const uint8_t anchorByte = patBytes[anchorOff];
        size_t pos = 0U;

        while (pos <= lastStart && results.size() < maxResults)
        {
            const size_t searchLen = (lastStart - pos) + 1U;
            const void* found = std::memchr(rawData + pos + anchorOff, anchorByte, searchLen);
            if (found == nullptr)
            {
                break;
            }

            const size_t candidatePos = static_cast<size_t>(static_cast<const uint8_t*>(found) - rawData) - anchorOff;
            if (MatchesAtOffset(rawData + candidatePos, patBytes, patMasks, patLen))
            {
                results.push_back(reinterpret_cast<uintptr_t>(rawData + candidatePos));
            }
            pos = candidatePos + 1U;
        }
    }
    catch (...)
    {
        results.clear();
    }

    return results;
}

std::vector<uintptr_t> ScanImage(const PeImage& image, const Pattern& pattern, size_t maxResults) noexcept
{
    std::vector<uintptr_t> results;
    if (!image.IsValid() || pattern.Empty() || maxResults == 0U)
    {
        return results;
    }

    try
    {
        const auto execRanges = image.ExecutableRanges();
        for (const auto& range : execRanges)
        {
            if (results.size() >= maxResults)
            {
                break;
            }
            const size_t remaining = maxResults - results.size();
            const auto rangeHits = Scan(range.bytes, pattern, remaining);
            results.insert(results.end(), rangeHits.begin(), rangeHits.end());
        }
    }
    catch (...)
    {
        results.clear();
    }

    return results;
}

std::optional<uintptr_t> ResolveRel32(uintptr_t address, size_t instructionOffset, size_t instructionLength) noexcept
{
    if (address == 0U || instructionLength < kMinRel32InstructionLen || instructionLength > kMaxX64InstructionLen)
    {
        return std::nullopt;
    }
    if (instructionOffset == 0U || instructionOffset + sizeof(int32_t) > instructionLength)
    {
        return std::nullopt;
    }

    int32_t relDisp = 0;
    std::memcpy(&relDisp, reinterpret_cast<const void*>(address + instructionOffset), sizeof(relDisp));

    const uint64_t nextRip = static_cast<uint64_t>(address) + static_cast<uint64_t>(instructionLength);
    const uint64_t target = nextRip + static_cast<uint64_t>(static_cast<int64_t>(relDisp));
    return static_cast<uintptr_t>(target);
}

std::optional<uintptr_t> DecodeBl(uintptr_t address) noexcept
{
    if (address == 0U)
    {
        return std::nullopt;
    }

    uint32_t insn = 0U;
    std::memcpy(&insn, reinterpret_cast<const void*>(address), sizeof(insn));

    // ARM64 BL 指令：bits[31:26] == 0b100101 (0x94000000)，bits[25:0] 为有符号字偏移 imm26
    if ((insn & 0xFC000000U) != 0x94000000U)
    {
        return std::nullopt;
    }

    const uint32_t imm26 = insn & 0x03FFFFFFU;
    const int64_t signedWords =
        (imm26 & 0x02000000U) != 0U ? static_cast<int64_t>(imm26 | 0xFFFFFFFFFC000000ULL) : static_cast<int64_t>(imm26);
    const uint64_t target = static_cast<uint64_t>(address) + static_cast<uint64_t>(signedWords * 4LL);
    return static_cast<uintptr_t>(target);
}

std::optional<uintptr_t> DecodeAdrpAdd(uintptr_t address) noexcept
{
    if (address == 0U)
    {
        return std::nullopt;
    }

    uint32_t adrpInsn = 0U;
    uint32_t addInsn = 0U;
    std::memcpy(&adrpInsn, reinterpret_cast<const void*>(address), sizeof(adrpInsn));
    std::memcpy(&addInsn, reinterpret_cast<const void*>(address + sizeof(uint32_t)), sizeof(addInsn));

    // 首条必须为 ADRP：op(bit31)=1，bits[28:24]=0b10000，且目的寄存器不能为 XZR (31)
    if ((adrpInsn & 0x9F000000U) != 0x90000000U)
    {
        return std::nullopt;
    }
    const uint32_t adrpRd = adrpInsn & 0x1FU;
    if (adrpRd == 31U)
    {
        return std::nullopt;
    }

    // 次条必须为 64 位 ADD (immediate)：sf=1, op=0, S=0, bits[28:23]=0b100010，且源寄存器 Rn 匹配 adrpRd
    if ((addInsn & 0xFF800000U) != 0x91000000U)
    {
        return std::nullopt;
    }
    const uint32_t addRn = (addInsn >> 5U) & 0x1FU;
    const uint32_t addRd = addInsn & 0x1FU;
    if (addRn != adrpRd || addRd == 31U)
    {
        return std::nullopt;
    }

    const uint32_t immlo = (adrpInsn >> 29U) & 0x3U;
    const uint32_t immhi = (adrpInsn >> 5U) & 0x7FFFFU;
    const uint32_t imm21 = (immhi << 2U) | immlo;
    const int64_t signedPages =
        (imm21 & 0x100000U) != 0U ? static_cast<int64_t>(imm21 | 0xFFFFFFFFFFE00000ULL) : static_cast<int64_t>(imm21);

    const uint64_t pcPage = static_cast<uint64_t>(address) & ~0xFFFULL;
    const uint64_t targetPage = pcPage + static_cast<uint64_t>(signedPages * 4096LL);

    const uint32_t sh = (addInsn >> 22U) & 0x1U;
    const uint32_t imm12 = (addInsn >> 10U) & 0xFFFU;
    const uint64_t byteOffset = static_cast<uint64_t>(imm12) << (sh != 0U ? 12U : 0U);

    return static_cast<uintptr_t>(targetPage + byteOffset);
}

} // namespace gp::base::pe
