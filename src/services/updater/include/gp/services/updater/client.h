#pragma once

#include <gp/base/config/config_store.h>
#include <gp/services/updater/updater.h>

#include <chrono>
#include <memory>

namespace gp::services::updater
{
inline constexpr auto kStartupDelay = std::chrono::minutes(5);
inline constexpr auto kCheckInterval = std::chrono::hours(24);

/// 非零时返回距下次检查的等待时间。仅成功写入本次尝试时间后才返回零。
[[nodiscard]] Result<std::chrono::seconds> ReserveBackgroundCheck(base::config::ConfigStore& store,
                                                                  uint32_t nowUtc) noexcept;

/// 手动检查不受后台节流限制。仅成功响应会更新提示，不缓存远端安装指令。
[[nodiscard]] Result<std::optional<AvailableUpdate>> CheckStable(base::config::ConfigStore& store,
                                                                 std::stop_token token) noexcept;
[[nodiscard]] bool HasUpdateHint(const base::config::ConfigStore& store) noexcept;
[[nodiscard]] bool CanInstallUpdates() noexcept;
[[nodiscard]] HRESULT DownloadAndInstall(const AvailableUpdate& update, const ProgressCallback& progress,
                                         std::stop_token token) noexcept;

/// 设置页持有一次下载，稍后安装不重复联网。关闭页面实例时清理未使用的安装包。
class UpdateSession
{
  public:
    UpdateSession();
    ~UpdateSession();
    UpdateSession(const UpdateSession&) = delete;
    UpdateSession& operator=(const UpdateSession&) = delete;
    [[nodiscard]] HRESULT Download(const AvailableUpdate& update, const ProgressCallback& progress,
                                   std::stop_token token) noexcept;
    [[nodiscard]] HRESULT Install(std::stop_token token) noexcept;

  private:
    UpdateService m_service;
    std::wstring m_path;
};

/// 宿主常驻期持有。首次到期前不读更新配置，也不启动下载线程。
class BackgroundChecks
{
  public:
    BackgroundChecks() noexcept;
    ~BackgroundChecks();
    /// store 必须比本对象存活更久。析构会取消请求并等待回调退出。
    [[nodiscard]] HRESULT Start(base::config::ConfigStore& store) noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace gp::services::updater
