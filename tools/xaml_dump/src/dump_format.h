#pragma once

#include <gp/base/config/value.h>
#include <gp/base/core/win32.h>
#include <gp/base/os/os_info.h>
#include <gp/engine/xaml/inspector.h>

#include <cstdint>
#include <nlohmann/json.hpp>
#include <span>
#include <string>

namespace gp::tools::xaml_dump
{
inline constexpr uint32_t kDumpSchemaVersion = 1U;

struct DumpMetadata
{
    DWORD processId = 0;
    base::os::OsInfo osInfo{};
    SYSTEMTIME localTime{};
    std::wstring filter;
};

struct DumpStats
{
    uint32_t totalElements = 0;
    uint32_t exportedElements = 0;
    uint32_t inspectedElements = 0;
    uint32_t rootCount = 0;
    uint32_t uiThreadCount = 0;
};

struct DumpDocument
{
    nlohmann::ordered_json json;
    DumpStats stats;
};

/// 将 RGBA 颜色格式化为 "#AARRGGBB"（大写十六进制）。
[[nodiscard]] std::string FormatColorArgb(base::config::Color color);

/// 生成默认导出文件名：xaml-<build>.<ubr>-<YYYYMMDD-HHMMSS>.json。
[[nodiscard]] std::wstring BuildDefaultDumpFileName(uint32_t build, uint32_t ubr, const SYSTEMTIME& localTime);

/// 将本地时间格式化为 ISO-8601 字符串：YYYY-MM-DDTHH:MM:SS。
[[nodiscard]] std::string FormatLocalTimestamp(const SYSTEMTIME& localTime);

/// 将原生架构码映射为可读字符串（x64 / arm64 / x86 / unknown）。
[[nodiscard]] std::string FormatMachineArch(USHORT nativeMachine);

/// 将扁平的元素快照组装为递归可视树 JSON；若 metadata.filter 非空，则仅保留匹配节点及其祖先链。
[[nodiscard]] DumpDocument BuildDumpDocument(std::span<const engine::xaml::ElementSnapshot> snapshots,
                                             const DumpMetadata& metadata);
} // namespace gp::tools::xaml_dump
