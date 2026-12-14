#pragma once

#include <gp/base/core/win32.h>

#include <cstddef>
#include <string_view>
#include <type_traits>
#include <variant>

namespace gp::engine::hook
{
/// 安装时复制名称。调用方须保持函数、可写指针槽及所在模块有效，直至成功卸载。
/// 安装后通过 original 调用原函数，期间不得自行改写指针槽。
struct HookSpec
{
    std::string_view name;
    void** target;
    void* detour;
};

/// 两处推导必须得到相同的函数类型（包括调用约定和 noexcept）。
template <class Fn>
    requires std::is_function_v<Fn>
[[nodiscard]] HookSpec MakeHook(std::string_view name, Fn*& original, Fn* detour) noexcept
{
    return {name, reinterpret_cast<void**>(&original), reinterpret_cast<void*>(detour)};
}
/// 指针槽挂钩的 replacement 须来自本模块中启用 CFG 的函数，并与原始签名匹配。
/// outOriginal 在替换前写入，成功卸载后仍保留，供正在返回的回调使用。
struct IatHookSpec
{
    std::string_view name;
    HMODULE module;
    std::string_view importDll;
    std::string_view funcName;
    void* replacement;
    void** outOriginal = nullptr;
};

struct VtableHookSpec
{
    std::string_view name;
    void* comInstanceOrVtable;
    size_t methodIndex;
    void* replacement;
    void** outOriginal;
};

using HookDefinition = std::variant<HookSpec, IatHookSpec, VtableHookSpec>;
} // namespace gp::engine::hook
