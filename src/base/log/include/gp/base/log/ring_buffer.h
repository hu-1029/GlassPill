#pragma once

// 最近 256 条日志的内存环形缓冲快照接口，供崩溃记录与诊断导出使用。

#include <cstddef>
#include <string>
#include <vector>

namespace gp::base::log
{

/// 内存环形缓冲固定容量（保留最近 256 条已记录日志）。
inline constexpr size_t kRecentLogCapacity = 256U;

/// 按时间先后顺序返回内存中保留的最近至多 256 条完整日志行（UTF-8，不含末尾换行符）。
/// 失败行为：尚未初始化、尚无日志记录或内存不足时返回空向量；线程安全，永不抛异常。
[[nodiscard]] std::vector<std::string> SnapshotRecent() noexcept;

} // namespace gp::base::log
