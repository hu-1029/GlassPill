#pragma once

#include <gp/base/core/result.h>
#include <gp/base/os/file_version.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace gp::services::updater
{
using base::os::FileVersion;

struct UpdatePackage
{
    std::wstring url;
    std::string sha256;
    uint64_t sizeBytes = 0;
    bool mandatory = false;
};

struct UpdateManifest
{
    uint32_t schemaVersion = 0;
    std::string channel;
    FileVersion latestVersion;
    uint32_t minOsBuild = 0;
    std::string releaseDate;
    std::string releaseNotesZh;
    std::string releaseNotesEn;
    // JSON 的 packages 对象至少提供一个受支持的架构。
    std::optional<UpdatePackage> x64;
    std::optional<UpdatePackage> arm64;

    [[nodiscard]] const UpdatePackage* PackageFor(USHORT nativeMachine) const noexcept;
};

/// 解析 UTF-8 清单。缺少必填字段、重复键、非法类型或不支持的架构集合均返回失败。
[[nodiscard]] Result<UpdateManifest> ParseManifest(std::string_view json) noexcept;

[[nodiscard]] constexpr bool IsNewerVersion(FileVersion current, FileVersion candidate) noexcept
{
    return candidate > current;
}
} // namespace gp::services::updater
