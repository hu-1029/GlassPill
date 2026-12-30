#pragma once
#include <gp/base/config/value.h>

namespace gp::ui::framework
{
using Color = base::config::Color;

struct ContrastColors
{
    Color window, text, highlight, highlightedText, disabled;
};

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
    Color controlHover, controlPressed, controlBorder, disabledFill, disabledText;
    Color onAccent, link, focus, selection, popup;
    struct Status
    {
        Color fill, icon;
    };
    Status info, success, warning, error;
    Color sidebar{}, selectedText{}, primary{}, primaryHover{}, primaryPressed{}, onPrimary{};
    float textScale = 1;
    bool highContrast = false;
    bool animations = true;

    [[nodiscard]] static Theme Derive(bool dark, Color accent) noexcept;
    [[nodiscard]] static Theme Appearance(bool dark, const ContrastColors* contrast = nullptr) noexcept;
    [[nodiscard]] static Theme FromSystem() noexcept;
};
} // namespace gp::ui::framework
