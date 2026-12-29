#pragma once

#include <gp/base/core/result.h>
#include <gp/contracts/ipc/catalog.h>
#include <gp/contracts/settings/profile_capabilities.h>

#include <functional>
#include <future>
#include <memory>
#include <span>
#include <stop_token>

namespace gp::services::catalog
{
namespace ipc = contracts::ipc;
namespace settings = contracts::settings;
inline constexpr size_t kDefaultIconBytes = 32U * 1024 * 1024;
inline constexpr uint32_t kCatalogModule = 0x43415431;
inline constexpr uint32_t kAdapterVersion = 1;
enum Capability : uint64_t
{
    Applications = 1,
    Desktop = 2,
    Icons = 4,
    Launch = 8
};
enum class Intent
{
    Preview,
    Import,
    UserAction
};

// 仅供受信任的目录适配器使用。identity 必须与显示名无关，locator 绝不进入快照。
struct SourceItem
{
    ipc::CatalogOrigin origin{};
    std::wstring identity;
    std::wstring locator;
    std::wstring displayName;
    HRESULT availability = S_OK;
    std::vector<uint8_t> nativeId;
};

struct Source
{
    virtual ~Source() = default;
    virtual HRESULT Subscribe(uint64_t capabilities) noexcept = 0;
    virtual void Unsubscribe() noexcept = 0;
    virtual HRESULT Enumerate(ipc::CatalogKind kind, std::stop_token stop, std::vector<SourceItem>& items) noexcept = 0;
    virtual HRESULT Decode(const SourceItem& item, uint32_t pixels, ipc::CatalogIcon& image) noexcept = 0;
    virtual HRESULT Open(const SourceItem& item) noexcept = 0;
};

using Snapshot = std::shared_ptr<const ipc::CatalogSnapshot>;
using Image = std::shared_ptr<const ipc::CatalogIcon>;
using IconTicket = std::shared_future<gp::Result<Image>>;

struct Options
{
    uint64_t session = 0;
    uint64_t revision = 0;
    settings::ProfileTarget target;
    size_t iconBytes = kDefaultIconBytes;
    // 后台线程发布或失败时通知宿主。只能投递消息，不同步等待宿主或销毁服务。
    std::function<void(ipc::CatalogKind, HRESULT)> changed;
};

// 一个宿主只创建一份。启停、消息转发和打开由宿主串行调用。读取和请求图标可并发。
class Catalog final
{
  public:
    [[nodiscard]] static gp::Result<std::unique_ptr<Catalog>> Start(
        std::unique_ptr<Source> source, Options options, std::span<const settings::CapabilityProbe> probes) noexcept;
    ~Catalog();
    [[nodiscard]] HRESULT Refresh(ipc::CatalogKind kind) noexcept;
    [[nodiscard]] gp::Result<Snapshot> Read(ipc::CatalogKind kind) const noexcept;
    [[nodiscard]] gp::Result<IconTicket> Request(ipc::CatalogIconKey key) noexcept;
    [[nodiscard]] HRESULT Dispatch(const ipc::CatalogOpen& request, size_t received, Intent intent) noexcept;
    [[nodiscard]] gp::Result<size_t> CachedBytes() const noexcept;
    [[nodiscard]] gp::Result<settings::CapabilityProbe> LookupProbe(const settings::ProfileTarget& target,
                                                                    Capability bit) const noexcept;

    struct Impl;
    explicit Catalog(std::unique_ptr<Impl> impl) noexcept;

  private:
    std::unique_ptr<Impl> m_impl;
};

// 复用宿主消息窗口。宿主保留 firstMessage 起连续两个消息号并转发给 ShellChanged。
[[nodiscard]] gp::Result<std::unique_ptr<Catalog>> StartShell(
    HWND owner, UINT firstMessage, Options options, std::span<const settings::CapabilityProbe> probes) noexcept;
[[nodiscard]] HRESULT ShellChanged(Catalog& catalog, UINT firstMessage, UINT message, WPARAM change,
                                   LPARAM process) noexcept;
} // namespace gp::services::catalog
