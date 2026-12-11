#pragma once

// IDA 风格特征码解析、内存与可执行节扫描，以及 x64 RIP-rel32 / ARM64 BL / ARM64 ADRP+ADD 最小指令解码工具。

#include <gp/base/core/result.h>
#include <gp/base/pe/pe_image.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace gp::base::pe
{

/// 编译后的字节特征码序列（支持固定字节与整字节通配符 '?' / '??'）。
class Pattern
{
  public:
    Pattern() noexcept = default;

    /// 以字节值数组与掩码数组（0xFF 表示精确匹配，0x00 表示通配符）构造特征码。
    Pattern(std::vector<uint8_t> bytes, std::vector<uint8_t> masks) noexcept;

    /// 返回特征码总字节长度；永不失败。
    [[nodiscard]] size_t Size() const noexcept
    {
        return m_bytes.size();
    }

    /// 判断特征码是否为空；永不失败。
    [[nodiscard]] bool Empty() const noexcept
    {
        return m_bytes.empty();
    }

    /// 返回特征码目标字节序列；永不失败。
    [[nodiscard]] std::span<const uint8_t> Bytes() const noexcept
    {
        return m_bytes;
    }

    /// 返回特征码掩码序列（0xFF = 固定字节，0x00 = 通配字节）；永不失败。
    [[nodiscard]] std::span<const uint8_t> Masks() const noexcept
    {
        return m_masks;
    }

  private:
    std::vector<uint8_t> m_bytes;
    std::vector<uint8_t> m_masks;
};

/// 解析 IDA 风格特征码字符串（以空白分隔，如 "48 8B ?? ?? E8 ? ? ? ?"，支持 "?" 与 "??" 通配整字节）。
/// 失败行为：空字符串、全空白、含非法十六进制字符或非双字符字节 token 时返回 E_INVALIDARG；
/// 内存不足返回 E_OUTOFMEMORY；永不抛异常。
[[nodiscard]] gp::Result<Pattern> ParsePattern(std::string_view patternText) noexcept;

/// 在给定字节区间 data 中扫描特征码，返回命中的起始虚拟地址（reinterpret_cast<uintptr_t>(data.data() + offset)）。
/// 默认最多返回 2 个结果（maxResults = 2），便于调用方以 results.size() == 1 判断命中是否唯一。
/// 失败行为：data 为空、pattern 为空、maxResults 为 0 或内存不足时返回空向量；永不抛异常。
[[nodiscard]] std::vector<uintptr_t> Scan(std::span<const std::byte> data, const Pattern& pattern,
                                          size_t maxResults = 2U) noexcept;

/// 仅在 PeImage 的所有可执行节（IMAGE_SCN_MEM_EXECUTE）中扫描特征码，返回命中的虚拟地址列表。
/// 失败行为：image 无效、pattern 为空、maxResults 为 0 或未命中时返回空向量；永不抛异常。
[[nodiscard]] std::vector<uintptr_t> ScanImage(const PeImage& image, const Pattern& pattern,
                                               size_t maxResults = 2U) noexcept;

/// 解析 x64 RIP 相对寻址指令（如 E8/E9 call/jmp：instructionOffset=1, instructionLength=5；
/// 48 8D 0D lea rcx,[rip+rel32]：instructionOffset=3, instructionLength=7）。
/// 其中 address 为指令起始虚拟地址，instructionOffset 为 4 字节有符号 rel32 位移在指令内的字节偏移，
/// instructionLength 为整条指令总字节长度（5 ~ 15）。
/// 失败行为：address 为 0、长度不在 [5, 15] 或偏移越出指令长度时返回 std::nullopt；永不抛异常。
[[nodiscard]] std::optional<uintptr_t> ResolveRel32(uintptr_t address, size_t instructionOffset,
                                                    size_t instructionLength) noexcept;

/// 解码 ARM64 32 位 BL（Branch with Link，高 6 位为 0b100101）指令，计算其 26 位有符号字偏移指向的目标虚拟地址。
/// 失败行为：address 为 0 或该地址处的 32 位指令不是合法 ARM64 BL 编码时返回 std::nullopt；永不抛异常。
[[nodiscard]] std::optional<uintptr_t> DecodeBl(uintptr_t address) noexcept;

/// 解码紧邻的一对 ARM64 ADRP + 64 位 ADD (immediate) 指令（位于 address 与 address + 4），还原目标虚拟地址。
/// 校验规则：首条为 ADRP Xtmp（非 XZR），次条为 64 位 ADD Xdest, Xtmp, #imm12{, LSL #12}（Rn 必须匹配 Xtmp）。
/// 失败行为：address 为 0、指令操作码不匹配或寄存器链不一致时返回 std::nullopt；永不抛异常。
[[nodiscard]] std::optional<uintptr_t> DecodeAdrpAdd(uintptr_t address) noexcept;

} // namespace gp::base::pe
