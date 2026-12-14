#pragma once

#include <string_view>
#include <type_traits>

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
} // namespace gp::engine::hook
