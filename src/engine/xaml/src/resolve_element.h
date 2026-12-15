#pragma once

#include <gp/engine/xaml/element_mirror.h>

#include <inspectable.h>

namespace gp::engine::xaml::detail
{
/// 仅在元素所属的 UI 线程解析；成功时调用方持有一个引用。
HRESULT ResolveElement(ElementHandle handle, IInspectable** result) noexcept;
} // namespace gp::engine::xaml::detail
