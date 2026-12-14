#pragma once

// 基于已加载模块 PeImage 执行架构匹配的特征码唯一扫描与相对跳转目标解码。

#include <gp/base/pe/pe_image.h>
#include <gp/engine/symbols/requirement.h>

#include <cstdint>
#include <span>
#include <string>

namespace gp::engine::symbols::detail
{

/// 深拷贝持有的特征码兜底项（脱离调用方传入的临时 string_view 生命周期）。
struct OwnedPatternFallback
{
    uint16_t machine = 0U;
    std::string pattern;
    int32_t offset = 0;
    PatternFallback::Resolve resolve = PatternFallback::Resolve::None;
};

/// 在模块可执行节内依次尝试同架构特征码规则；仅当特征码在模块可执行节内命中唯一（1 次）
/// 且解码后的最终目标地址同样位于当前模块的可执行节内时，返回目标函数地址，否则返回 nullptr。
[[nodiscard]] void* TryMatchPatternFallbacks(const base::pe::PeImage& image,
                                             std::span<const OwnedPatternFallback> fallbacks) noexcept;

} // namespace gp::engine::symbols::detail
