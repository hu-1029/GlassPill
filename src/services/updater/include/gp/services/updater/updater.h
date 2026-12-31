#pragma once

#include <gp/services/updater/manifest.h>

#include <functional>
#include <stop_token>
#include <utility>

namespace gp::services::updater
{
struct CheckOptions
{
    std::wstring manifestUrl;
    FileVersion currentVersion;
    std::string channel = "stable";
};

struct AvailableUpdate
{
    FileVersion version;
    std::string releaseDate;
    std::string releaseNotesZh;
    std::string releaseNotesEn;
    UpdatePackage package;
    // 签名原文随选中的包传递。下载与安装前均按内置公钥复核。
    std::string releaseProof{};
};

/// 仅接受本项目正式版和对应架构的签名安装包。
[[nodiscard]] Result<std::optional<AvailableUpdate>> ParseGitHubRelease(std::string_view json, FileVersion current,
                                                                        USHORT machine, uint32_t osBuild) noexcept;
[[nodiscard]] Result<std::optional<AvailableUpdate>> CheckGitHubRelease(FileVersion current,
                                                                        std::stop_token token = {}) noexcept;

using ProgressCallback = std::function<void(uint64_t downloaded, uint64_t total)>;

/// 仅供用户进程使用。发布者由应用提供，绝不从远端清单读取。
/// 在工作线程串行调用，同一实例保留最近一次校验通过的安装包信息。
/// Async 方法等待异步 WinHTTP 操作完成后返回，取消时返回 ERROR_CANCELLED 对应的 HRESULT。
class UpdateService
{
  public:
    explicit UpdateService(std::wstring expectedSubjectName) : m_publisher(std::move(expectedSubjectName)) {}

    [[nodiscard]] Result<std::optional<AvailableUpdate>> CheckAsync(const CheckOptions& options,
                                                                    std::stop_token stopToken = {}) const noexcept;

    [[nodiscard]] Result<std::wstring> DownloadAndVerifyAsync(const AvailableUpdate& update,
                                                              const ProgressCallback& progressCallback = {},
                                                              std::stop_token stopToken = {}) noexcept;

    /// 仅允许启动本实例最近校验通过的包。成功表示已启动 msiexec。
    [[nodiscard]] HRESULT LaunchInstaller(std::wstring_view msiPath, bool silent = false,
                                          std::stop_token stopToken = {}) const noexcept;

  private:
    std::wstring m_publisher;
    std::wstring m_verifiedPath;
    std::string m_verifiedHash;
    std::string m_verifiedProof;
};
} // namespace gp::services::updater
