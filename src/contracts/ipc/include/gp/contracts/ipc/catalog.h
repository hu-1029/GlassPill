#pragma once

#include <gp/base/core/win32.h>

#include <compare>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

namespace gp::contracts::ipc
{
inline constexpr uint32_t kCatalogVersion = 1;
inline constexpr uint32_t kMaxIconPixels = 512;
inline constexpr HRESULT kStaleCatalog = HRESULT_FROM_WIN32(ERROR_TRANSACTIONAL_CONFLICT);

enum class CatalogKind : uint32_t
{
    Applications = 1,
    Desktop = 2
};
enum class CatalogOrigin : uint32_t
{
    Application = 1,
    Packaged,
    Personal,
    PublicDesktop,
    Virtual
};

// 仅在宿主本次目录会话内有效。target 在改名时可保持，generation 限定路径引用的寿命。
struct CatalogRef
{
    uint64_t session = 0;
    uint64_t generation = 0;
    uint64_t target = 0;
    CatalogKind kind = CatalogKind::Applications;
    uint32_t version = kCatalogVersion;
    auto operator<=>(const CatalogRef&) const = default;
};

struct CatalogIconKey
{
    CatalogRef item;
    uint32_t pixels = 0;
    auto operator<=>(const CatalogIconKey&) const = default;
};

// 容器只作宿主内值对象，禁止按内存布局跨进程发送。
struct CatalogEntry
{
    CatalogRef ref;
    CatalogOrigin origin{};
    std::wstring displayName;
    HRESULT availability = E_FAIL;
};

struct CatalogSnapshot
{
    uint32_t version = kCatalogVersion;
    CatalogKind kind{};
    uint64_t session = 0;
    uint64_t generation = 0;
    std::vector<CatalogEntry> entries;
};

struct CatalogIcon
{
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> bgra;
};

// 不含路径、参数或「用户已点击」标志。动作来源由宿主在消息外独立判断。
struct CatalogOpen
{
    uint32_t length = sizeof(CatalogOpen);
    uint32_t version = kCatalogVersion;
    uint64_t requestId = 0;
    uint64_t revision = 0;
    CatalogRef item;
};
static_assert(sizeof(CatalogOpen) == 56 && std::is_trivially_copyable_v<CatalogOpen>);

[[nodiscard]] inline HRESULT ValidateCatalogOpen(const CatalogOpen& request, size_t received, uint64_t session,
                                                 uint64_t revision) noexcept
{
    if (request.version != kCatalogVersion || request.item.version != kCatalogVersion)
        return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (!session || request.item.session != session)
        return E_ACCESSDENIED;
    if (received != sizeof(CatalogOpen) || request.length != received || !request.requestId || !request.item.target ||
        !request.item.generation ||
        (request.item.kind != CatalogKind::Applications && request.item.kind != CatalogKind::Desktop))
        return E_INVALIDARG;
    return request.revision == revision ? S_OK : kStaleCatalog;
}
} // namespace gp::contracts::ipc
