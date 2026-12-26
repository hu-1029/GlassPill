#pragma once

#include <gp/base/core/noncopyable.h>
#include <gp/engine/runtime/feature_context.h>
#include <gp/engine/xaml/rule_engine.h>

#include "transition_coordinator.h"

#include <memory>
#include <span>
#include <vector>

namespace gp::features::taskbar_transparency
{
class AccentController;

namespace detail
{
enum class Part
{
    Fill,
    Stroke,
    Icons,
    Tray
};

struct Host
{
    HWND window;
    HWND island;
    HMONITOR monitor;
    DWORD threadId;
    bool primary;
};

/// 优先沿镜像祖先链查找宿主；缺少宿主时只接受线程唯一对应的任务栏。
[[nodiscard]] const Host* ResolveHost(const engine::xaml::ElementMirror& mirror, engine::xaml::ElementHandle element,
                                      std::span<const Host> hosts);

struct Appearance
{
    contracts::settings::TaskbarShape shape;
    engine::dwm::WindowEffect effect;
    CapsuleMetrics metrics;
    engine::xaml::TransitionSpec transition;
    bool hideBorder;
    Phase phase = Phase::Normal;
};

using Actions = std::vector<engine::xaml::PropertyAction>;
[[nodiscard]] Actions ElementActions(Part part, const Appearance& appearance, bool hovered, bool embedded = false);
[[nodiscard]] Actions BackdropActions(RECT content, const Appearance& appearance, bool visible, UINT dpi);
[[nodiscard]] Actions FullWidthBackdrop(RECT bounds, Appearance appearance, UINT dpi);
[[nodiscard]] RECT PhysicalBounds(RECT bounds, POINT origin, UINT dpi) noexcept;
} // namespace detail

/// 控制器及其宿主、DWM 服务在同一引擎线程上启停。
class XamlBackground final : private base::core::NonMovable
{
  public:
    using HostEnumerator = std::vector<detail::Host> (*)();
    explicit XamlBackground(AccentController& accent, HostEnumerator enumerate = nullptr) noexcept
        : m_accent(accent), m_enumerate(enumerate)
    {
    }
    ~XamlBackground() noexcept;
    [[nodiscard]] HRESULT Start(engine::runtime::FeatureContext& context,
                                const TransparencySettings& settings) noexcept;
    void Stop() noexcept;
    void OnSettingsChanged(const TransparencySettings& settings) noexcept;
    void Forget(HMONITOR monitor) noexcept;
    [[nodiscard]] HRESULT SetAppearance(HMONITOR monitor, contracts::settings::TaskbarShape effectiveShape,
                                        engine::dwm::WindowEffect effect, CapsuleMetrics metrics,
                                        engine::xaml::TransitionSpec transition, Phase phase = Phase::Normal,
                                        TransitionExecutor::Completion completed = {}) noexcept;
    [[nodiscard]] bool IsStarted() const noexcept
    {
        return m_state != nullptr;
    }
    [[nodiscard]] HRESULT DegradedReason() const noexcept
    {
        return m_degradedHr;
    }

  private:
    struct State;
    std::shared_ptr<State> m_state;
    AccentController& m_accent;
    HostEnumerator m_enumerate;
    HRESULT m_degradedHr = S_OK;
};
} // namespace gp::features::taskbar_transparency
