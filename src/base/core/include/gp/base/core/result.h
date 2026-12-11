#pragma once

// 统一返回值错误处理类型：Result<T>、Result<void>、Ok()、Fail() 与提前返回宏 GP_RETURN_IF_FAILED_RESULT。

#include <gp/base/core/assert.h>
#include <gp/base/core/win32.h>

#include <type_traits>
#include <utility>
#include <variant>

namespace gp::base::core
{

/// 内部错误包装类型，用于使 Fail(hr) 可隐式转换为任意 Result<T> 或 Result<void>。
struct UnexpectedError
{
    HRESULT code = E_FAIL;
};

/// 构造失败结果标记；若传入的 HRESULT 为成功码（SUCCEEDED），会自动归一化为 E_FAIL。
/// 永不抛异常。
[[nodiscard]] constexpr UnexpectedError Fail(HRESULT hr) noexcept
{
    return UnexpectedError{FAILED(hr) ? hr : E_FAIL};
}

/// 持有成功值 T 或失败 HRESULT 的统一结果类型。
/// 除 T 自身的构造/拷贝/移动可能抛异常外，所有查询与访问接口均为 noexcept。
template <class T> class Result
{
    static_assert(!std::is_reference_v<T>, "Result<T> 不支持引用类型。");
    static_assert(!std::is_same_v<std::remove_cv_t<T>, UnexpectedError>,
                  "Result<T> 不支持 UnexpectedError 作为值类型。");

  public:
    using ValueType = T;

    /// 从左值构造成功结果。
    /// 失败行为：仅取决于 T 的拷贝构造是否可能抛异常。
    Result(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>)
        requires std::is_copy_constructible_v<T>
        : m_storage(std::in_place_index<1>, value)
    {
    }

    /// 从右值构造成功结果（支持仅可移动类型）。
    /// 失败行为：仅取决于 T 的移动构造是否可能抛异常。
    Result(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>)
        requires std::is_move_constructible_v<T>
        : m_storage(std::in_place_index<1>, std::move(value))
    {
    }

    /// 原位构造成功结果，避免多余的临时对象移动。
    /// 失败行为：仅取决于 T 的对应构造函数是否可能抛异常。
    template <class... Args>
    explicit Result(std::in_place_t, Args&&... args) noexcept(std::is_nothrow_constructible_v<T, Args&&...>)
        requires std::is_constructible_v<T, Args&&...>
        : m_storage(std::in_place_index<1>, std::forward<Args>(args)...)
    {
    }

    /// 从 Fail(hr) 构造失败结果；若 error.code 非失败码则自动归一化为 E_FAIL。
    /// 永不抛异常。
    Result(UnexpectedError error) noexcept
        : m_storage(std::in_place_index<0>, UnexpectedError{FAILED(error.code) ? error.code : E_FAIL})
    {
    }

    /// 判断是否持有有效结果值；永不失败。
    [[nodiscard]] bool Ok() const noexcept
    {
        return m_storage.index() == 1;
    }

    /// 判断是否处于失败状态；永不失败。
    [[nodiscard]] bool Failed() const noexcept
    {
        return m_storage.index() != 1;
    }

    /// 布尔上下文快捷判断，等价于 Ok()；永不失败。
    [[nodiscard]] explicit operator bool() const noexcept
    {
        return Ok();
    }

    /// 返回失败时的 HRESULT；当结果成功时返回 S_OK；永不失败。
    [[nodiscard]] HRESULT Error() const noexcept
    {
        if (const auto* err = std::get_if<0>(&m_storage); err != nullptr)
        {
            return err->code;
        }
        return S_OK;
    }

    /// 获取内部值的可变左值引用。
    /// 失败行为：调用前必须确保 Ok() 为 true；在失败状态下调用会触发 GP_ASSERT 并导致未定义行为。
    [[nodiscard]] T& Value() & noexcept
    {
        GP_ASSERT(Ok());
        return *std::get_if<1>(&m_storage);
    }

    /// 获取内部值的只读左值引用。
    /// 失败行为：调用前必须确保 Ok() 为 true；在失败状态下调用会触发 GP_ASSERT 并导致未定义行为。
    [[nodiscard]] const T& Value() const& noexcept
    {
        GP_ASSERT(Ok());
        return *std::get_if<1>(&m_storage);
    }

    /// 获取内部值的右值引用，便于移出仅可移动对象。
    /// 失败行为：调用前必须确保 Ok() 为 true；在失败状态下调用会触发 GP_ASSERT 并导致未定义行为。
    [[nodiscard]] T&& Value() && noexcept
    {
        GP_ASSERT(Ok());
        return std::move(*std::get_if<1>(&m_storage));
    }

    /// 获取内部值的只读右值引用。
    /// 失败行为：调用前必须确保 Ok() 为 true；在失败状态下调用会触发 GP_ASSERT 并导致未定义行为。
    [[nodiscard]] const T&& Value() const&& noexcept
    {
        GP_ASSERT(Ok());
        return std::move(*std::get_if<1>(&m_storage));
    }

    /// 成功时返回内部值的拷贝，失败时返回 defaultValue 转换后的默认值。
    /// 失败行为：仅取决于 T 拷贝或默认值转换是否可能抛异常。
    template <class U>
    [[nodiscard]] T ValueOr(U&& defaultValue) const& noexcept(std::is_nothrow_copy_constructible_v<T> &&
                                                              std::is_nothrow_convertible_v<U, T>)
        requires std::is_copy_constructible_v<T> && std::is_convertible_v<U, T>
    {
        if (const auto* val = std::get_if<1>(&m_storage); val != nullptr)
        {
            return *val;
        }
        return static_cast<T>(std::forward<U>(defaultValue));
    }

    /// 右值版本：成功时移出内部值，失败时返回 defaultValue 转换后的默认值（支持仅可移动类型）。
    /// 失败行为：仅取决于 T 移动或默认值转换是否可能抛异常。
    template <class U>
    [[nodiscard]] T ValueOr(U&& defaultValue) && noexcept(std::is_nothrow_move_constructible_v<T> &&
                                                          std::is_nothrow_convertible_v<U, T>)
        requires std::is_move_constructible_v<T> && std::is_convertible_v<U, T>
    {
        if (auto* val = std::get_if<1>(&m_storage); val != nullptr)
        {
            return std::move(*val);
        }
        return static_cast<T>(std::forward<U>(defaultValue));
    }

  private:
    std::variant<UnexpectedError, T> m_storage;
};

/// Result<void> 特化：仅表示操作成功（S_OK）或失败（HRESULT），不携带数据负载。
/// 所有操作均为 constexpr noexcept，永不抛异常。
template <> class Result<void>
{
  public:
    using ValueType = void;

    /// 默认构造表示成功（S_OK）；永不失败。
    constexpr Result() noexcept = default;

    /// 从 Fail(hr) 构造失败结果；若 error.code 非失败码则自动归一化为 E_FAIL；永不失败。
    constexpr Result(UnexpectedError error) noexcept : m_error(FAILED(error.code) ? error.code : E_FAIL) {}

    /// 从任意 HRESULT 构造 Result<void>：SUCCEEDED 归一化为 S_OK，FAILED 保留原错误码；永不失败。
    [[nodiscard]] static constexpr Result FromHResult(HRESULT hr) noexcept
    {
        return SUCCEEDED(hr) ? Result() : Result(UnexpectedError{hr});
    }

    /// 判断操作是否成功；永不失败。
    [[nodiscard]] constexpr bool Ok() const noexcept
    {
        return SUCCEEDED(m_error);
    }

    /// 判断操作是否失败；永不失败。
    [[nodiscard]] constexpr bool Failed() const noexcept
    {
        return FAILED(m_error);
    }

    /// 布尔上下文快捷判断，等价于 Ok()；永不失败。
    [[nodiscard]] constexpr explicit operator bool() const noexcept
    {
        return Ok();
    }

    /// 返回错误码（成功时为 S_OK）；永不失败。
    [[nodiscard]] constexpr HRESULT Error() const noexcept
    {
        return m_error;
    }

    /// 兼容泛型模板的无值访问接口；失败状态下调用会触发 GP_ASSERT，永不抛异常。
    void Value() const noexcept
    {
        GP_ASSERT(Ok());
    }

  private:
    HRESULT m_error = S_OK;
};

/// 构造成功的 Result<void>；永不抛异常。
[[nodiscard]] constexpr Result<void> Ok() noexcept
{
    return Result<void>();
}

/// 以给定值构造成功的 Result<T>（自动推导去除引用与 cv 限定后的值类型）。
/// 失败行为：仅取决于 T 自身的构造是否可能抛异常。
template <class T>
[[nodiscard]] Result<std::decay_t<T>> Ok(T&& value) noexcept(std::is_nothrow_constructible_v<std::decay_t<T>, T&&>)
{
    return Result<std::decay_t<T>>(std::forward<T>(value));
}

/// 显式指定目标类型构造失败的 Result<T>；若 hr 非失败码则归一化为 E_FAIL；永不抛异常。
template <class T> [[nodiscard]] Result<T> Fail(HRESULT hr) noexcept
{
    return Result<T>(UnexpectedError{FAILED(hr) ? hr : E_FAIL});
}

} // namespace gp::base::core

namespace gp
{

// 依据执行约定 5.3 将 Result / Ok / Fail 暴露到 gp 顶层命名空间，便于全仓库统一书写 gp::Result<T>。
using base::core::Fail;
using base::core::Ok;
using base::core::Result;

} // namespace gp

/// 当表达式 expr 返回的 Result 处于失败状态时，立即从当前函数返回对应的 Fail(hr)。
/// 要求：当前函数返回类型必须为任意 gp::Result<U>（含 Result<void>）；expr 仅求值一次。
#define GP_RETURN_IF_FAILED_RESULT(expr)                                                                               \
    do                                                                                                                 \
    {                                                                                                                  \
        const auto& _gp_result_ = (expr);                                                                              \
        if (_gp_result_.Failed())                                                                                      \
        {                                                                                                              \
            return ::gp::base::core::Fail(_gp_result_.Error());                                                        \
        }                                                                                                              \
    } while (false)
