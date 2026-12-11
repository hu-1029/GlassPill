#pragma once

// 通用所有权约束混入基类：NonCopyable 与 NonMovable。

namespace gp::base::core
{

/// 禁止拷贝但允许移动的混入基类。
/// 派生类无法拷贝构造或拷贝赋值，但可正常使用移动语义；构造与析构均不失败。
class NonCopyable
{
  protected:
    constexpr NonCopyable() noexcept = default;
    ~NonCopyable() noexcept = default;

    NonCopyable(NonCopyable&&) noexcept = default;
    NonCopyable& operator=(NonCopyable&&) noexcept = default;

  public:
    NonCopyable(const NonCopyable&) = delete;
    NonCopyable& operator=(const NonCopyable&) = delete;
};

/// 禁止拷贝且禁止移动的混入基类。
/// 适用于具有固定内存地址、线程句柄绑定或注册外部回调的对象；构造与析构均不失败。
class NonMovable
{
  protected:
    constexpr NonMovable() noexcept = default;
    ~NonMovable() noexcept = default;

  public:
    NonMovable(const NonMovable&) = delete;
    NonMovable& operator=(const NonMovable&) = delete;
    NonMovable(NonMovable&&) = delete;
    NonMovable& operator=(NonMovable&&) = delete;
};

} // namespace gp::base::core
