#pragma once

// 操作系统真实版本信息查询与 Windows 版本号分类工具。

#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <cstdint>
#include <string>

namespace gp::base::os
{

/// 操作系统版本与架构描述信息。
struct OsInfo
{
    uint32_t major = 0;
    uint32_t minor = 0;
    uint32_t build = 0;
    uint32_t ubr = 0;
    std::wstring displayVersion;
    std::wstring editionId;
    USHORT nativeMachine = IMAGE_FILE_MACHINE_UNKNOWN;
    bool isServer = false;
};

/// Windows 发布版本代际分类枚举。
enum class WindowsRelease
{
    Unknown,
    Win10,
    Win11_21H2,
    Win11_22H2,
    Win11_23H2,
    Win11_24H2,
    Win11_25H2,
    Win11_Future,
};

/// 查询当前系统的真实版本信息。
/// 版本号通过 ntdll!RtlGetVersion 读取（不受兼容性清单影响），UBR / DisplayVersion / EditionID
/// 从 64 位视图注册表补充读取，原生架构通过 IsWow64Process2 获取。
/// 失败行为：当 RtlGetVersion 不可用或调用失败时返回失败 HRESULT；可选注册表项缺失时会安全保留默认值；永不抛异常。
[[nodiscard]] gp::Result<OsInfo> QueryOsInfo() noexcept;

/// 将系统内部版本号（Build）映射为对应的 WindowsRelease 分类（映射表集中维护）。
/// 失败行为：未命中已知范围且不大于 26200 时返回 WindowsRelease::Unknown；永不抛异常。
[[nodiscard]] WindowsRelease ClassifyBuild(uint32_t build) noexcept;

/// 判断系统信息是否满足指定的最低 Build 版本号要求。
/// 失败行为：不满足时返回 false；永不抛异常。
[[nodiscard]] bool MeetsMinimumBuild(const OsInfo& info, uint32_t minBuild) noexcept;

} // namespace gp::base::os
