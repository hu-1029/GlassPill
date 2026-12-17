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
} // namespace gp::ui::framework
