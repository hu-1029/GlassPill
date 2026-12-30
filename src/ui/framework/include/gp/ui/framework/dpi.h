#pragma once
#include <cmath>
#include <cstdint>

namespace gp::ui::framework
{
struct Dpi
{
    static constexpr uint32_t kDefault = 96;
    uint32_t value = kDefault;

    [[nodiscard]] constexpr float Scale() const noexcept
    {
        return value ? static_cast<float>(value) / kDefault : 1.0f;
    }
    [[nodiscard]] constexpr float ToDip(int pixels) const noexcept
    {
        return static_cast<float>(pixels) / Scale();
    }
    [[nodiscard]] int ToPixels(float dip) const noexcept
    {
        return static_cast<int>(std::lround(dip * Scale()));
    }
};

// 保留未舍入的窗口长度。只有用户调整尺寸后才从新的物理边界取值。
class WindowLength
{
  public:
    [[nodiscard]] int ScaleTo(int pending, Dpi current, Dpi target) noexcept
    {
        if (current.ToPixels(m_dip) != pending)
            m_dip = current.ToDip(pending);
        return target.ToPixels(m_dip);
    }

  private:
    float m_dip = 0;
};
} // namespace gp::ui::framework
