#pragma once

// 高性能异步滚动日志接口：调用方零阻塞、分级过滤零开销、UTF-8 窄字符格式化（兼容宽字符串参数）。

#include <gp/base/core/strings.h>
#include <gp/base/log/ring_buffer.h>

#include <cstdint>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace std
{

/// 为 std::format（char 窄字符格式串）提供 std::wstring_view 格式化适配，内部自动转为 UTF-8。
/// 失败行为：非法 UTF-16 序列或内存不足时输出空字符串，不抛异常。
template <> struct formatter<wstring_view, char> : formatter<string_view, char>
{
    template <class FormatContext> auto format(wstring_view value, FormatContext& ctx) const
    {
        const string utf8 = ::gp::base::core::WideToUtf8(value);
        return formatter<string_view, char>::format(utf8, ctx);
    }
};

/// 为 std::format（char 窄字符格式串）提供 std::wstring 格式化适配，委托给 std::wstring_view 特化。
/// 失败行为：同 formatter<wstring_view, char>。
template <> struct formatter<wstring, char> : formatter<wstring_view, char>
{
    template <class FormatContext> auto format(const wstring& value, FormatContext& ctx) const
    {
        return formatter<wstring_view, char>::format(wstring_view(value), ctx);
    }
};

} // namespace std

namespace gp::base::log
{

/// 日志严重级别，按从详到严递增；Off 表示完全关闭日志输出。
enum class LogLevel : uint8_t
{
    Trace = 0,
    Debug = 1,
    Info = 2,
    Warn = 3,
    Error = 4,
    Fatal = 5,
    Off = 6,
};

/// 异步滚动日志初始化配置；目录与文件基名由调用方传入，本模块不含任何产品专属硬编码路径。
struct LogConfig
{
    std::wstring directory;
    std::wstring fileBaseName;
    LogLevel minLevel = LogLevel::Info;
    uint32_t maxFileBytes = 2U * 1024U * 1024U;
    uint32_t maxFiles = 5U;
#if defined(_DEBUG)
    bool debuggerOutput = true;
#else
    bool debuggerOutput = false;
#endif
    uint32_t queueCapacity = 4096U;
};

/// 初始化全局异步滚动日志并启动单个后台写盘线程；若已初始化则先安全关闭旧实例再重建。
/// 失败行为：目录为空、无法创建目录、文件不可写或线程创建失败时静默降级为空操作，绝不抛异常或弹窗。
void InitializeLogging(const LogConfig& config) noexcept;

/// 关闭全局异步日志并尽力将队列内剩余日志刷盘，最多等待后台线程退出 1 秒。
/// 失败行为：可重复调用（幂等），未初始化时直接返回；超时后安全返回而不终止进程；永不抛异常。
void ShutdownLogging() noexcept;

/// 运行期动态调整最低日志记录级别；线程安全、永不失败。
void SetMinLevel(LogLevel minLevel) noexcept;

/// 快速查询指定级别的日志当前是否启用（用于宏前置短路判断）。
/// 失败行为：未初始化、级别低于 minLevel 或 minLevel 为 Off 时返回 false；永不抛异常。
[[nodiscard]] bool ShouldLog(LogLevel level) noexcept;

/// 同步等待已入队日志写入并刷新到磁盘（供崩溃路径或测试使用，最多等待 500 毫秒）。
/// 失败行为：未初始化时直接返回；等待超时或磁盘写入失败时静默返回，绝不抛异常。
void FlushSync() noexcept;

namespace detail
{

/// 将已格式化完成的 UTF-8 日志正文投递至有界异步队列与内存环形缓冲。
/// 失败行为：未初始化或队列正关闭时丢弃；队列满时淘汰最旧日志并累计丢弃计数；永不抛异常。
void EnqueueMessage(LogLevel level, std::string_view tag, std::string message) noexcept;

/// 内部格式化并投递辅助函数，仅在 ShouldLog(level) 为 true 时调用。
/// 失败行为：std::format 或内存分配抛异常时静默吞掉，绝不向外传播异常。
template <class... Args>
void FormatAndLog(LogLevel level, std::string_view tag, std::format_string<Args...> fmt, Args&&... args) noexcept
{
    try
    {
        std::string message = std::format(fmt, std::forward<Args>(args)...);
        EnqueueMessage(level, tag, std::move(message));
    }
    catch (...)
    {
    }
}

} // namespace detail

} // namespace gp::base::log

#define GP_LOG_IMPL(level, tag, ...)                                                                                   \
    do                                                                                                                 \
    {                                                                                                                  \
        if (::gp::base::log::ShouldLog(level))                                                                         \
        {                                                                                                              \
            ::gp::base::log::detail::FormatAndLog((level), (tag), __VA_ARGS__);                                        \
        }                                                                                                              \
    } while (false)

/// 输出 Trace 级别日志（UTF-8 std::format 语法）；低于 minLevel 时零格式化开销。
#define GP_LOG_TRACE(tag, ...) GP_LOG_IMPL(::gp::base::log::LogLevel::Trace, tag, __VA_ARGS__)

/// 输出 Debug 级别日志（UTF-8 std::format 语法）；低于 minLevel 时零格式化开销。
#define GP_LOG_DEBUG(tag, ...) GP_LOG_IMPL(::gp::base::log::LogLevel::Debug, tag, __VA_ARGS__)

/// 输出 Info 级别日志（UTF-8 std::format 语法）；低于 minLevel 时零格式化开销。
#define GP_LOG_INFO(tag, ...) GP_LOG_IMPL(::gp::base::log::LogLevel::Info, tag, __VA_ARGS__)

/// 输出 Warn 级别日志（UTF-8 std::format 语法）；低于 minLevel 时零格式化开销。
#define GP_LOG_WARN(tag, ...) GP_LOG_IMPL(::gp::base::log::LogLevel::Warn, tag, __VA_ARGS__)

/// 输出 Error 级别日志（UTF-8 std::format 语法）；低于 minLevel 时零格式化开销。
#define GP_LOG_ERROR(tag, ...) GP_LOG_IMPL(::gp::base::log::LogLevel::Error, tag, __VA_ARGS__)

/// 输出 Fatal 级别日志（UTF-8 std::format 语法）；低于 minLevel 时零格式化开销。
#define GP_LOG_FATAL(tag, ...) GP_LOG_IMPL(::gp::base::log::LogLevel::Fatal, tag, __VA_ARGS__)
