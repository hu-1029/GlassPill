#include "pattern_matcher.h"

#include <gp/base/pe/pattern.h>

#include <cstddef>
#include <optional>

namespace gp::engine::symbols::detail
{
namespace
{

// 识别常见 x64 RIP 相对寻址代码引用指令并安全校验边界后还原目标虚拟地址：
// - E8 / E9 rel32 (CALL / JMP, 5 字节)
// - 0F 80..8F rel32 (Jcc near, 6 字节)
// - [REX 40..4F] 8D /r (ModR/M mod=00, rm=101: LEA reg, [rip + rel32], 6 或 7 字节)
std::optional<uintptr_t> DecodeX64Rel32Site(const base::pe::PeImage& image, uint32_t rva, uintptr_t address) noexcept
{
    const auto firstSlice = image.Slice(rva, 2U);
    if (!firstSlice.has_value())
    {
        return std::nullopt;
    }

    const uint8_t b0 = std::to_integer<uint8_t>(firstSlice->data()[0]);
    const uint8_t b1 = std::to_integer<uint8_t>(firstSlice->data()[1]);

    if (b0 == 0xE8U || b0 == 0xE9U)
    {
        if (!image.Slice(rva, 5U).has_value())
        {
            return std::nullopt;
        }
        return base::pe::ResolveRel32(address, 1U, 5U);
    }

    if (b0 == 0x0FU && (b1 & 0xF0U) == 0x80U)
    {
        if (!image.Slice(rva, 6U).has_value())
        {
            return std::nullopt;
        }
        return base::pe::ResolveRel32(address, 2U, 6U);
    }

    if (b0 == 0x8DU && (b1 & 0xC7U) == 0x05U)
    {
        if (!image.Slice(rva, 6U).has_value())
        {
            return std::nullopt;
        }
        return base::pe::ResolveRel32(address, 2U, 6U);
    }

    if (b0 >= 0x40U && b0 <= 0x4FU && b1 == 0x8DU)
    {
        const auto leaSlice = image.Slice(rva, 7U);
        if (!leaSlice.has_value())
        {
            return std::nullopt;
        }
        const uint8_t modrm = std::to_integer<uint8_t>(leaSlice->data()[2]);
        if ((modrm & 0xC7U) == 0x05U)
        {
            return base::pe::ResolveRel32(address, 3U, 7U);
        }
    }

    return std::nullopt;
}

} // namespace

void* TryMatchPatternFallbacks(const base::pe::PeImage& image,
                               std::span<const OwnedPatternFallback> fallbacks) noexcept
{
    if (!image.IsValid() || fallbacks.empty())
    {
        return nullptr;
    }

    const uint16_t imageMachine = image.Machine();
    const uintptr_t baseAddr = image.BaseAddress();
    const uint32_t sizeOfImage = image.SizeOfImage();

    for (const auto& fb : fallbacks)
    {
        if (fb.machine != imageMachine || fb.pattern.empty())
        {
            continue;
        }

        const auto parsed = base::pe::ParsePattern(fb.pattern);
        if (parsed.Failed())
        {
            continue;
        }

        // maxResults = 2：仅当可执行节内命中结果严格为 1 处时才具备唯一性，多处命中拒绝冒险使用
        const auto hits = base::pe::ScanImage(image, parsed.Value(), 2U);
        if (hits.size() != 1U)
        {
            continue;
        }

        const uintptr_t hitAddr = hits[0];
        if (hitAddr < baseAddr || (hitAddr - baseAddr) >= sizeOfImage)
        {
            continue;
        }

        const int64_t candidateRvaSigned =
            static_cast<int64_t>(hitAddr - baseAddr) + static_cast<int64_t>(fb.offset);
        if (candidateRvaSigned < 0 || candidateRvaSigned >= static_cast<int64_t>(sizeOfImage))
        {
            continue;
        }

        const uint32_t candidateRva = static_cast<uint32_t>(candidateRvaSigned);
        const uintptr_t candidateAddr = baseAddr + static_cast<uintptr_t>(candidateRva);

        std::optional<uintptr_t> resolved;
        switch (fb.resolve)
        {
        case PatternFallback::Resolve::None:
            resolved = candidateAddr;
            break;
        case PatternFallback::Resolve::Rel32:
            resolved = DecodeX64Rel32Site(image, candidateRva, candidateAddr);
            break;
        case PatternFallback::Resolve::Arm64Bl:
            if (image.Slice(candidateRva, 4U).has_value())
            {
                resolved = base::pe::DecodeBl(candidateAddr);
            }
            break;
        case PatternFallback::Resolve::Arm64AdrpAdd:
            if (image.Slice(candidateRva, 8U).has_value())
            {
                resolved = base::pe::DecodeAdrpAdd(candidateAddr);
            }
            break;
        }

        if (!resolved.has_value())
        {
            continue;
        }

        const uintptr_t targetAddr = *resolved;
        if (targetAddr < baseAddr || (targetAddr - baseAddr) >= sizeOfImage)
        {
            continue;
        }

        const uint32_t targetRva = static_cast<uint32_t>(targetAddr - baseAddr);
        if (!image.IsExecutableRva(targetRva))
        {
            continue;
        }

        return reinterpret_cast<void*>(targetAddr);
    }

    return nullptr;
}

} // namespace gp::engine::symbols::detail
