#pragma once

#include <gp/base/core/win32.h>
#include <gp/contracts/settings/theme_manifest.h>

#include <span>

namespace gp::services::themes
{
// 调用者传入用户选定、已打开的本地文件，同步借用句柄，独立读指针，不按包内路径打开任何文件。
[[nodiscard]] gp::Result<contracts::settings::ThemePreview> PreviewLocalPackage(
    HANDLE file, std::span<const contracts::settings::ThemeModule> modules,
    std::span<const contracts::settings::CapabilityProbe> probes) noexcept;
} // namespace gp::services::themes
