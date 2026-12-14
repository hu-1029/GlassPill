#pragma once

#include <gp/base/core/win32.h>

#include <functional>
#include <string_view>
#include <type_traits>
#include <utility>

namespace gp::engine::safety
{
namespace detail
{
using Callback = void (*)(void*, HRESULT&);
HRESULT InvokeGuarded(std::string_view tag, Callback callback, void* context) noexcept;
} // namespace detail

/// 同步执行，不复制可调用对象。void 成功返回 S_OK，HRESULT 原样透传。
/// 仅隔离可恢复的结构化异常，不保证 SEH 异常点以下的 C++ 局部对象得到析构。
template <class F> HRESULT GuardedCall(std::string_view tag, F&& fn) noexcept
{
    auto invoke = [&fn]([[maybe_unused]] HRESULT& result) {
        if constexpr (std::is_void_v<std::invoke_result_t<F&&>>)
        {
            std::invoke(std::forward<F>(fn));
        }
        else
        {
            result = std::invoke(std::forward<F>(fn));
        }
    };
    return detail::InvokeGuarded(
        tag, [](void* context, HRESULT& result) { (*static_cast<decltype(invoke)*>(context))(result); }, &invoke);
}
} // namespace gp::engine::safety
