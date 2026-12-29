#pragma once

#include <gp/base/core/result.h>
#include <gp/base/ipc/seqlock.h>
#include <gp/base/ipc/shared_memory.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <type_traits>

namespace gp::contracts::ipc
{
inline constexpr uint32_t kDisplayVersion = 1;
inline constexpr uint32_t kDisplayMagic = 0x31535044;
inline constexpr HRESULT kDisplayStale = HRESULT_FROM_WIN32(ERROR_RETRY);
inline constexpr HRESULT kDisplayUnsupported = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

struct DisplayEpoch
{
    uint64_t session = 0;
    uint64_t generation = 0;
    bool operator==(const DisplayEpoch&) const = default;
};

// 物理桌面坐标，右、下边界不含在内。逻辑原点固定在本屏左上角。
struct DisplayRect
{
    int32_t left = 0, top = 0, right = 0, bottom = 0;
    bool operator==(const DisplayRect&) const = default;
};

struct DisplayPoint
{
    int32_t x = 0, y = 0;
    bool operator==(const DisplayPoint&) const = default;
};

struct LogicalPoint
{
    double x = 0, y = 0;
};

struct DisplayTarget
{
    uint64_t key = 0; // ProfileV2.display，0 仅允许全局配置。
    DisplayRect bounds;
    DisplayRect work;
    uint32_t dpi = 0;
    uint32_t rotation = 0; // 顺时针角度，边界已经旋转。
    uint32_t refreshNumerator = 0;
    uint32_t refreshDenominator = 0;
    uint32_t primary = 0;
    HRESULT identity = E_PENDING;
    wchar_t source[32]{}; // 仅本世代与 GDI 窗口匹配，绝不持久化。
};

struct DisplaySnapshot
{
    DisplayEpoch epoch;
    uint32_t version = kDisplayVersion;
    uint32_t build = 0;
    uint32_t revision = 0;
    uint32_t architecture = 0;
    HRESULT status = E_PENDING;
    uint32_t count = 0;
    std::array<DisplayTarget, 32> targets{};
};
static_assert(sizeof(DisplayTarget) == 128 && sizeof(DisplaySnapshot) == 4136);
static_assert(std::is_trivially_copyable_v<DisplaySnapshot>);
using DisplaySection = base::ipc::SharedSection<base::ipc::SeqLock<DisplaySnapshot>>;

[[nodiscard]] inline bool ValidGeometry(const DisplayTarget& t) noexcept
{
    const auto& b = t.bounds;
    const auto& w = t.work;
    return t.dpi >= 48 && t.dpi <= 960 && w.left < w.right && w.top < w.bottom && b.left <= w.left && b.top <= w.top &&
           b.right >= w.right && b.bottom >= w.bottom;
}

[[nodiscard]] inline gp::Result<LogicalPoint> ToLogical(const DisplayTarget& t, DisplayPoint p) noexcept
{
    if (!ValidGeometry(t))
        return gp::Fail(E_INVALIDARG);
    return LogicalPoint{(double(p.x) - t.bounds.left) * 96.0 / t.dpi, (double(p.y) - t.bounds.top) * 96.0 / t.dpi};
}

[[nodiscard]] inline gp::Result<DisplayPoint> ToPhysical(const DisplayTarget& t, LogicalPoint p) noexcept
{
    if (!ValidGeometry(t))
        return gp::Fail(E_INVALIDARG);
    const auto x = std::round(p.x * t.dpi / 96.0 + t.bounds.left);
    const auto y = std::round(p.y * t.dpi / 96.0 + t.bounds.top);
    const auto fits = [](double v) { return v >= INT32_MIN && v <= INT32_MAX; };
    if (!fits(x) || !fits(y))
        return gp::Fail(E_INVALIDARG);
    return DisplayPoint{static_cast<int32_t>(x), static_cast<int32_t>(y)};
}

[[nodiscard]] inline HRESULT ValidateDisplays(const DisplaySnapshot& s) noexcept
{
    if (s.version != kDisplayVersion)
        return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (FAILED(s.status))
        return s.status;
    if (s.status != S_OK || !s.epoch.session || !s.epoch.generation || !s.build || !s.architecture || !s.count ||
        s.count > s.targets.size())
        return E_INVALIDARG;
    const DisplayTarget* primary = nullptr;
    for (uint32_t i = 0; i < s.count; ++i)
    {
        const auto& t = s.targets[i];
        for (const auto ch : t.source)
            if (ch >= L'a' && ch <= L'z')
                return E_INVALIDARG;
        if (!ValidGeometry(t) || !t.source[0] || t.source[31] || t.primary > 1 || t.rotation > 270 || t.rotation % 90 ||
            !t.refreshNumerator || !t.refreshDenominator || (t.key ? t.identity != S_OK : !FAILED(t.identity)))
            return E_INVALIDARG;
        for (uint32_t j = 0; j < i; ++j)
        {
            const auto& other = s.targets[j];
            if (t.key && t.key == other.key)
                return E_INVALIDARG;
            if (std::wstring_view(t.source) == other.source &&
                (t.key || other.key || t.bounds != other.bounds || t.work != other.work || t.dpi != other.dpi ||
                 t.primary != other.primary))
                return E_INVALIDARG;
        }
        if (t.primary)
        {
            if (primary && std::wstring_view(primary->source) != t.source)
                return E_INVALIDARG;
            primary = &t;
        }
    }
    return primary ? S_OK : E_INVALIDARG;
}
} // namespace gp::contracts::ipc
