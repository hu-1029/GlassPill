#pragma once

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>

#include <functional>
#include <memory>

namespace gp::engine::runtime
{
/// 仅在显式卸载的引擎线程上收集清理任务。最后一项执行或被丢弃后，在释放线程上通知一次。
class UnloadScope final : private base::core::NonMovable
{
  public:
    explicit UnloadScope(std::function<void(HRESULT)> completed, bool upgrade = false);
    ~UnloadScope() noexcept;

    [[nodiscard]] static bool Active() noexcept;
    [[nodiscard]] static bool ForUpgrade() noexcept;
    static void Track(std::function<void()>& task) noexcept;
    static void Fail(HRESULT error) noexcept;

  private:
    struct State;
    std::shared_ptr<State> m_state;
    UnloadScope* m_previous;
    bool m_upgrade;
};
} // namespace gp::engine::runtime
