#pragma once

#include <gp/base/core/noncopyable.h>

#include <atomic>
#include <cstdint>
#include <string_view>

namespace gp::engine::hook
{
class HookRegistry;

/// 使用固定的功能组名。计数器按名称在安装时创建，入口查找无锁、无分配。
class CallGuard final : private base::core::NonMovable
{
  public:
    class Scope final : private base::core::NonMovable
    {
      public:
        explicit Scope(std::string_view group) noexcept;
        ~Scope() noexcept;

      private:
        CallGuard* m_guard;
    };

    [[nodiscard]] static uint32_t ActiveCount(std::string_view group) noexcept;

  private:
    friend class HookRegistry;
    static void Prepare(std::string_view group);
    std::atomic<uint32_t> m_count{0};
};
} // namespace gp::engine::hook

#define GP_HOOK_JOIN_IMPL(a, b) a##b
#define GP_HOOK_JOIN(a, b) GP_HOOK_JOIN_IMPL(a, b)
#define GP_HOOK_GUARD(group)                                                                                           \
    const ::gp::engine::hook::CallGuard::Scope GP_HOOK_JOIN(gpCallScope, __COUNTER__)                                  \
    {                                                                                                                  \
        group                                                                                                          \
    }
