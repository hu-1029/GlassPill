#pragma once

#include <gp/base/core/result.h>
#include <gp/engine/xaml/element_mirror.h>

#include <cstddef>
#include <string_view>
#include <utility>

namespace gp::engine::xaml
{
struct SelectorPart
{
    std::wstring type;
    std::wstring name;
    std::vector<std::pair<std::wstring, std::wstring>> filters;
    bool directChild = false;
};

struct Selector
{
    std::vector<SelectorPart> parts;
};

struct SelectorError
{
    size_t position = 0; // UTF-16 偏移，从零开始，输入末尾也可作为出错位置。
    std::wstring_view message;
};

[[nodiscard]] gp::Result<Selector> ParseSelector(std::wstring_view text) noexcept;
[[nodiscard]] gp::Result<Selector> ParseSelector(std::wstring_view text, SelectorError& error) noexcept;
[[nodiscard]] bool Matches(const Selector& selector, ElementHandle handle, const ElementMirror& mirror);
} // namespace gp::engine::xaml
