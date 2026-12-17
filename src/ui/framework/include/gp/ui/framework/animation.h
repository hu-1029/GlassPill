#pragma once
#include <gp/ui/framework/metrics.h>

#include <algorithm>
#include <cmath>

namespace gp::ui::framework
{
// 从当前显示值重新定向，快速反向操作时不会跳回上一个端点。
class Animation
{
  public:
    explicit Animation(float value = 0) noexcept : m_start(value), m_end(value), m_value(value) {}
    void Start(float target) noexcept
    {
        if (target != m_end)
        {
            m_start = m_value;
            m_end = target;
            m_elapsed = 0;
        }
    }
    bool Advance(float seconds) noexcept
    {
        if (m_value == m_end)
            return false;
        m_elapsed += std::max(0.0f, seconds);
        const float t = std::min(1.0f, m_elapsed / metrics::kTransitionSeconds);
        const float remaining = 1 - t;
        m_value = std::lerp(m_start, m_end, 1 - remaining * remaining * remaining);
        return m_value != m_end;
    }
    [[nodiscard]] float Value() const noexcept
    {
        return m_value;
    }

  private:
    float m_start, m_end, m_value, m_elapsed{};
};
} // namespace gp::ui::framework
