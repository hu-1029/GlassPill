#pragma once

// 功能模块声明内部符号定位需求与特征码兜底的数据模型。

#include <cstdint>
#include <span>
#include <string_view>

namespace gp::engine::symbols
{

/// 单条架构相关的特征码扫描兜底规则。
/// 扫描模块可执行节得到唯一命中地址 hit 后，先计算 candidate = hit + offset，再按 resolve 解码最终函数入口：
/// - Resolve::None：candidate 即为目标函数入口地址；
/// - Resolve::Rel32：candidate 指向 x64 RIP 相对寻址指令起始处（如 E8/E9 call/jmp、0F 8x jcc、[REX] 8D lea）；
/// - Resolve::Arm64Bl：candidate 指向 ARM64 32 位 BL 指令起始处；
/// - Resolve::Arm64AdrpAdd：candidate 指向紧邻的一对 ARM64 ADRP + 64 位 ADD 指令起始处。
struct PatternFallback
{
    enum class Resolve
    {
        None,
        Rel32,
        Arm64Bl,
        Arm64AdrpAdd,
    };

    uint16_t machine = 0U;
    std::string_view pattern{};
    int32_t offset = 0;
    Resolve resolve = Resolve::None;
};

/// 单个目标符号的定位需求声明。
struct SymbolRequirement
{
    std::wstring_view module{};
    std::string_view symbol{};
    bool decorated = false;
    std::span<const PatternFallback> fallbacks{};
    bool optional = false;
};

/// 单个目标符号的解析结果与地址来源分类。
struct ResolvedSymbol
{
    enum class Source
    {
        Cache,
        HostResolved,
        Pattern,
        NotFound,
    };

    std::string_view symbol{};
    void* address = nullptr;
    Source source = Source::NotFound;
};

} // namespace gp::engine::symbols
