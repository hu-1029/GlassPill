#pragma once

#include <gp/base/config/config_store.h>
#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>

#include <cstdint>

namespace gp::engine::safety
{
inline constexpr uint32_t kDefaultCrashThreshold = 3U;

/// 由引擎线程串行管理。store 指向产品根键，生命周期必须覆盖本对象及定时回调。
class CrashGuard final : private base::core::NonMovable
{
  public:
    explicit CrashGuard(base::config::ConfigStore& store, uint32_t threshold = kDefaultCrashThreshold,
                        uint32_t stableMs = 30000U) noexcept;
    /// 析构只撤销定时器，异常退出不能抹去失败证据。
    ~CrashGuard() noexcept;

    /// 启动功能前先持久化计数，重复调用会重新计算稳定期。
    HRESULT Arm() noexcept;
    /// 宿主命令卸载或 explorer 正常退出时显式调用。
    HRESULT Disarm() noexcept;

    [[nodiscard]] gp::Result<uint32_t> FailureCount() const noexcept;
    [[nodiscard]] bool IsCrashLoop() const noexcept;
    [[nodiscard]] uint32_t Threshold() const noexcept
    {
        return m_threshold;
    }

  private:
    void CancelTimer() noexcept;
    static void CALLBACK OnStable(PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER) noexcept;

    base::config::ConfigStore& m_store;
    uint32_t m_threshold;
    uint32_t m_stableMs;
    PTP_TIMER m_timer = nullptr;
};
} // namespace gp::engine::safety
