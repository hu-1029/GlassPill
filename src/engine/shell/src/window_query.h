#pragma once

#include <gp/engine/shell/shell_surfaces.h>

#include <optional>
#include <string_view>

namespace gp::engine::shell::detail
{
[[nodiscard]] bool IsWindowCloaked(HWND hwnd) noexcept;
[[nodiscard]] std::optional<ShellSurface> QuerySurface(HWND hwnd, std::wstring_view className,
                                                       std::optional<ShellSurface> filter = {}) noexcept;
} // namespace gp::engine::shell::detail
