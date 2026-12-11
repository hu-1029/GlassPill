#pragma once

// RAII 作用域退出守卫：在离开当前作用域时自动执行清理回调，支持移动转移与手动解除（Dismiss）。

#include <type_traits>
#include <utility>

namespace gp::base::core
{

/// 通用作用域退出守卫模板。
/// 仅支持移动语义、禁止拷贝；析构时若仍处于激活状态则执行回调，回调若意外抛异常会被吞掉以防终止进程。
template <class Fn> class ScopeExit
{
  public:
    /// 用指定可调用对象构造处于激活状态的守卫。
    /// 失败行为：取决于 Fn 的移动构造是否可能抛异常；正常移动后保证析构时触发回调。
    explicit ScopeExit(Fn fn) noexcept(std::is_nothrow_move_constructible_v<Fn>) : m_fn(std::move(fn)), m_active(true)
    {
    }

    /// 移动构造：接管源守卫的回调与激活状态，并将源守卫置为非激活（避免重复执行）。
    /// 失败行为：取决于 Fn 的移动构造是否可能抛异常。
    ScopeExit(ScopeExit&& other) noexcept(std::is_nothrow_move_constructible_v<Fn>)
        : m_fn(std::move(other.m_fn)), m_active(std::exchange(other.m_active, false))
    {
    }

    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete;
    ScopeExit& operator=(ScopeExit&&) = delete;

    /// 析构函数：若未被 Dismiss 且未移出，则调用清理回调；永不向外传播异常。
    ~ScopeExit() noexcept
    {
        if (m_active)
        {
            if constexpr (std::is_nothrow_invocable_v<Fn&>)
            {
                m_fn();
            }
            else
            {
                try
                {
                    m_fn();
                }
                catch (...)
                {
                }
            }
        }
    }

    /// 取消本次作用域退出时的回调执行；可重复调用，永不失败。
    void Dismiss() noexcept
    {
        m_active = false;
    }

    /// 查询守卫当前是否仍处于激活状态；永不失败。
    [[nodiscard]] bool Active() const noexcept
    {
        return m_active;
    }

  private:
    Fn m_fn;
    bool m_active = false;
};

template <class Fn> ScopeExit(Fn) -> ScopeExit<std::decay_t<Fn>>;

/// 构造一个带命名能力的 ScopeExit 守卫，便于后续调用 Dismiss() 或按值返回。
/// 失败行为：仅在 Fn 构造抛异常时失败，函数本身不引入额外错误。
template <class Fn>
[[nodiscard]] ScopeExit<std::decay_t<Fn>> MakeScopeExit(Fn&& fn) noexcept(
    std::is_nothrow_constructible_v<std::decay_t<Fn>, Fn&&>)
{
    return ScopeExit<std::decay_t<Fn>>(std::forward<Fn>(fn));
}

namespace detail
{

/// GP_SCOPE_EXIT 宏内部辅助标签。
enum class ScopeExitTag
{
};

/// 将匿名 lambda 包装为 ScopeExit 守卫；失败行为同 MakeScopeExit。
template <class Fn>
[[nodiscard]] ScopeExit<std::decay_t<Fn>> operator+(ScopeExitTag, Fn&& fn) noexcept(
    std::is_nothrow_constructible_v<std::decay_t<Fn>, Fn&&>)
{
    return ScopeExit<std::decay_t<Fn>>(std::forward<Fn>(fn));
}

} // namespace detail

} // namespace gp::base::core

#define GP_SCOPE_EXIT_CONCAT_IMPL(a, b) a##b
#define GP_SCOPE_EXIT_CONCAT(a, b) GP_SCOPE_EXIT_CONCAT_IMPL(a, b)

/// 声明一个匿名作用域退出守卫，用法：`GP_SCOPE_EXIT { cleanup(); };`。
/// 如需手动取消（Dismiss）或移动所有权，请改用 gp::base::core::MakeScopeExit。
#define GP_SCOPE_EXIT                                                                                                  \
    const auto GP_SCOPE_EXIT_CONCAT(_gp_scope_exit_, __COUNTER__) =                                                    \
        ::gp::base::core::detail::ScopeExitTag{} + [&]()
