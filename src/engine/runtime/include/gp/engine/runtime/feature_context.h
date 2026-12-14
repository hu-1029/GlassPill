#pragma once

// 功能模块运行期上下文：向 IFeature 提供引擎服务查询、只读设置、系统版本、日志标签辅助与状态上报接口。

#include <gp/base/config/config_store.h>
#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>
#include <gp/base/log/log.h>
#include <gp/base/os/os_info.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/engine/runtime/service_registry.h>

#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace gp::engine::runtime
{

/// 功能模块状态枚举别名（与跨进程共享状态契约保持同一底层类型）。
using FeatureStatus = contracts::ipc::FeatureStatus;

/// 注入给每个功能模块的专属运行期上下文；由 FeatureManager 为每个已注册功能持久持有。
class FeatureContext final : private base::core::NonMovable
{
  public:
    /// 功能主动状态上报回调签名：接收目标状态与关联的 HRESULT 错误或诊断码。
    using StatusReporter = std::function<void(FeatureStatus, HRESULT)>;

    /// 构造指定功能的运行期上下文；services、config 与 osInfo 的生命周期须覆盖本上下文对象。
    FeatureContext(std::string_view featureId, const ServiceRegistry& services, const base::config::ConfigStore& config,
                   const base::os::OsInfo& osInfo, StatusReporter statusReporter = {});

    FeatureContext(std::string_view, const ServiceRegistry&&, const base::config::ConfigStore&, const base::os::OsInfo&,
                   StatusReporter = {}) = delete;
    FeatureContext(std::string_view, const ServiceRegistry&, const base::config::ConfigStore&&, const base::os::OsInfo&,
                   StatusReporter = {}) = delete;
    FeatureContext(std::string_view, const ServiceRegistry&, const base::config::ConfigStore&, const base::os::OsInfo&&,
                   StatusReporter = {}) = delete;

    /// 获取只读引擎服务注册表（功能通过 ctx.Services().Get<T>() 或 Require<T>() 访问引擎服务）。
    [[nodiscard]] const ServiceRegistry& Services() const noexcept
    {
        return m_services;
    }

    /// 获取当前生效的只读设置存储门面。
    [[nodiscard]] const base::config::ConfigStore& Config() const noexcept
    {
        return *m_config;
    }

    /// 获取当前操作系统的真实版本与架构描述信息。
    [[nodiscard]] const base::os::OsInfo& Os() const noexcept
    {
        return m_osInfo;
    }

    /// 获取当前功能的唯一 ASCII 标识符（例如 "taskbar_transparency"）。
    [[nodiscard]] std::string_view FeatureId() const noexcept
    {
        return m_featureId;
    }

    /// 获取预格式化的日志模块标签（格式为 "feature.<id>"），可直接传给 GP_LOG_* 宏。
    [[nodiscard]] std::string_view LogTag() const noexcept
    {
        return m_logTag;
    }

    /// 以当前功能专属日志标签输出 Trace 级别日志；低于全局级别时零格式化开销，永不抛异常。
    template <class... Args> void LogTrace(std::format_string<Args...> fmt, Args&&... args) const noexcept
    {
        LogWithLevel(base::log::LogLevel::Trace, fmt, std::forward<Args>(args)...);
    }

    /// 以当前功能专属日志标签输出 Debug 级别日志；低于全局级别时零格式化开销，永不抛异常。
    template <class... Args> void LogDebug(std::format_string<Args...> fmt, Args&&... args) const noexcept
    {
        LogWithLevel(base::log::LogLevel::Debug, fmt, std::forward<Args>(args)...);
    }

    /// 以当前功能专属日志标签输出 Info 级别日志；低于全局级别时零格式化开销，永不抛异常。
    template <class... Args> void LogInfo(std::format_string<Args...> fmt, Args&&... args) const noexcept
    {
        LogWithLevel(base::log::LogLevel::Info, fmt, std::forward<Args>(args)...);
    }

    /// 以当前功能专属日志标签输出 Warn 级别日志；低于全局级别时零格式化开销，永不抛异常。
    template <class... Args> void LogWarn(std::format_string<Args...> fmt, Args&&... args) const noexcept
    {
        LogWithLevel(base::log::LogLevel::Warn, fmt, std::forward<Args>(args)...);
    }

    /// 以当前功能专属日志标签输出 Error 级别日志；低于全局级别时零格式化开销，永不抛异常。
    template <class... Args> void LogError(std::format_string<Args...> fmt, Args&&... args) const noexcept
    {
        LogWithLevel(base::log::LogLevel::Error, fmt, std::forward<Args>(args)...);
    }

    /// 向运行时主动上报当前功能的状态与关联 HRESULT（例如部分子能力降级或运行期故障自检）；永不抛异常。
    void ReportStatus(FeatureStatus status, HRESULT hr = S_OK) noexcept;

  private:
    friend class FeatureManager;

    void SetConfig(const base::config::ConfigStore& config) noexcept
    {
        m_config = &config;
    }

    template <class... Args>
    void LogWithLevel(base::log::LogLevel level, std::format_string<Args...> fmt, Args&&... args) const noexcept
    {
        if (base::log::ShouldLog(level))
        {
            base::log::detail::FormatAndLog(level, m_logTag, fmt, std::forward<Args>(args)...);
        }
    }

    std::string m_featureId;
    std::string m_logTag;
    const ServiceRegistry& m_services;
    const base::config::ConfigStore* m_config;
    const base::os::OsInfo& m_osInfo;
    StatusReporter m_statusReporter;
};

} // namespace gp::engine::runtime
