#pragma once

#include <gp/base/core/noncopyable.h>

#include <cstddef>

namespace gp::engine::hook
{
/// 每个钩子可传入独立的 thread_local 深度变量。重入时直接调用 original。
class ReentrancyGuard final : private base::core::NonMovable
{
  public:
    explicit ReentrancyGuard(size_t& depth = s_depth) noexcept : m_depth(depth)
    {
        ++m_depth;
    }
    ~ReentrancyGuard() noexcept
    {
        --m_depth;
    }
    [[nodiscard]] bool IsReentrant() const noexcept
    {
        return m_depth > 1;
    }

  private:
    inline static thread_local size_t s_depth = 0;
    size_t& m_depth;
};
} // namespace gp::engine::hook
