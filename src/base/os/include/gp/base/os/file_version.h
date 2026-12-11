#pragma once

// 可执行文件 / DLL 版本号结构体与 VERSIONINFO 读取工具。

#include <gp/base/core/result.h>

#include <compare>
#include <cstdint>
#include <string_view>

namespace gp::base::os
{

/// 四段式 Windows 文件版本号（major.minor.build.revision），支持全序比较运算符。
struct FileVersion
{
    uint16_t major = 0;
    uint16_t minor = 0;
    uint16_t build = 0;
    uint16_t revision = 0;

    /// 按 major → minor → build → revision 顺序执行三路比较；永不失败。
    [[nodiscard]] constexpr auto operator<=>(const FileVersion&) const noexcept = default;

    /// 判断两个版本号是否完全相等；永不失败。
    [[nodiscard]] constexpr bool operator==(const FileVersion&) const noexcept = default;
};

/// 读取指定 PE 文件（EXE / DLL）的固定版本资源信息（基于 GetFileVersionInfoW + VS_FIXEDFILEINFO）。
/// 失败行为：path 为空返回 E_INVALIDARG；文件不存在、无版本资源或签名损坏返回对应失败 HRESULT；永不抛异常。
[[nodiscard]] gp::Result<FileVersion> GetFileVersion(std::wstring_view path) noexcept;

} // namespace gp::base::os
