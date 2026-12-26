#pragma once

#include <gp/engine/xaml/selector.h>

namespace gp::engine::xaml::detail
{
// 规则遍历已取得叶节点快照，供同一批选择器共享。
[[nodiscard]] bool MatchesNode(const Selector& selector, const ElementNode& leaf, const ElementMirror& mirror);
} // namespace gp::engine::xaml::detail
