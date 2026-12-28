#pragma once

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>
#include <gp/engine/runtime/feature_context.h>

#include "settings_model.h"

#include <wil/resource.h>

#include <cstdint>

namespace gp::features::taskbar_transparency
{

class TransitionCoordinator;

/// 进程内挂钩累计诊断，计数包含控制器自身经过入口的调用。
struct AccentHookStats
{
    uint64_t accentCalls;
    engine::dwm::AccentPolicy lastAccent;
    uint64_t backdropCalls;
    DWORD lastAttribute;
    DWORD lastValue;
};

/// 控制面只在引擎 STA 上串行使用。挂钩线程仅访问独立的静态原子快照。
class AccentController final : private base::core::NonMovable
{
  public:
    explicit AccentController(const TransitionCoordinator* transitions = nullptr) noexcept : m_transitions(transitions)
    {
    }
    ~AccentController() noexcept;

    [[nodiscard]] HRESULT Start(engine::runtime::FeatureContext& context) noexcept;
    // 先监听并枚举任务栏，XAML 启动后再启用防回滚保护。
    [[nodiscard]] HRESULT StartEffects(engine::runtime::FeatureContext& context,
                                       const TransparencySettings& settings) noexcept;
    [[nodiscard]] HRESULT EnableProtection() noexcept;
    void Stop() noexcept;
    void OnSettingsChanged(const TransparencySettings& settings) noexcept;

    [[nodiscard]] HRESULT Apply(HWND hwnd, engine::dwm::WindowEffect effect) noexcept;

    [[nodiscard]] static AccentHookStats Stats() noexcept;
    [[nodiscard]] bool IsStarted() const noexcept
    {
        return m_context != nullptr;
    }
    [[nodiscard]] bool HooksInstalled() const noexcept
    {
        return m_hooksInstalled;
    }
    [[nodiscard]] HRESULT DegradedReason() const noexcept
    {
        return m_degradedHr;
    }

  private:
    void Discover(HWND hwnd) noexcept;
    static void CALLBACK OnWindowEvent(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG object, LONG child, DWORD,
                                       DWORD) noexcept;

    engine::runtime::FeatureContext* m_context = nullptr;
    const TransitionCoordinator* m_transitions;
    TransparencySettings m_settings{};
    wil::unique_hmodule m_view;
    HWINEVENTHOOK m_events = nullptr;
    bool m_hooksInstalled = false;
    HRESULT m_degradedHr = S_OK;
};

} // namespace gp::features::taskbar_transparency
