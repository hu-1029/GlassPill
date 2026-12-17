#pragma once
#include <gp/base/config/value.h>

namespace gp::ui::framework
{
using Color = base::config::Color;

struct Theme
{
    bool dark;
    Color accent;
    Color accentHover;
    Color accentPressed;
    Color text;
    Color textSecondary;
    Color background;
    Color cardBackground;
    Color cardBorder;
    Color controlFill;

    [[nodiscard]] static Theme Derive(bool dark, Color accent) noexcept;
    [[nodiscard]] static Theme FromSystem() noexcept;
};
} // namespace gp::ui::framework
