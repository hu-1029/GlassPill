#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace gp::base::math
{
// 单调时钟由调用方提供。先做整数差再转浮点，避免大时间戳丢失低位。
[[nodiscard]] constexpr double Progress(uint64_t nowUs, uint64_t startUs, uint64_t durationUs) noexcept
{
    if (nowUs < startUs)
        return 0;
    const auto elapsed = nowUs - startUs;
    return elapsed >= durationUs ? 1.0 : static_cast<double>(elapsed) / static_cast<double>(durationUs);
}

template <class T> [[nodiscard]] constexpr T EaseOut(T t) noexcept
{
    const T remaining = 1 - std::clamp(t, T{0}, T{1});
    return 1 - remaining * remaining * remaining;
}

// 零阻尼参数沿用已有控件的三次缓出。其余取临界阻尼阶跃响应，归一化到有限时长。
[[nodiscard]] inline double Curve(double t, uint32_t decay) noexcept
{
    if (!(t > 0))
        return 0;
    if (t >= 1)
        return 1;
    if (!decay)
        return EaseOut(t);
    const auto response = [](double x) { return 1 - (1 + x) * std::exp(-x); };
    return std::clamp(response(t * decay) / response(decay), 0.0, 1.0);
}

// 按预乘透明度插值，避免全透明端点的隐藏色污染过渡。输出还原为直通 ARGB。
[[nodiscard]] inline uint32_t MixArgb(uint32_t from, uint32_t to, double t) noexcept
{
    if (!(t > 0) || from == to)
        return from;
    if (t >= 1)
        return to;
    const double a = from >> 24, b = to >> 24;
    const double alpha = std::lerp(a, b, t);
    const auto opacity = static_cast<uint32_t>(std::lround(alpha));
    if (!opacity)
        return 0;
    uint32_t color = opacity << 24;
    for (unsigned shift = 0; shift < 24; shift += 8)
    {
        const auto channel = std::lerp(((from >> shift) & 255U) * a, ((to >> shift) & 255U) * b, t) / alpha;
        color |= static_cast<uint32_t>(std::lround(channel)) << shift;
    }
    return color;
}

struct Box
{
    double left{}, top{}, right{}, bottom{}, radius{};
    bool operator==(const Box&) const = default;

    [[nodiscard]] bool Valid() const noexcept
    {
        return std::isfinite(left) && std::isfinite(top) && std::isfinite(right) && std::isfinite(bottom) &&
               std::isfinite(right - left) && std::isfinite(bottom - top) && right >= left && bottom >= top &&
               std::isfinite(radius) && radius >= 0;
    }

    [[nodiscard]] double Radius() const noexcept
    {
        return std::min(radius, 0.5 * std::min(right - left, bottom - top));
    }

    // 与矩形裁剪规则一致，右下边界排除。圆角和绘制使用同一个有效半径。
    [[nodiscard]] bool Contains(double x, double y) const noexcept
    {
        if (!Valid() || !(x >= left && y >= top && x < right && y < bottom))
            return false;
        const auto r = Radius();
        if (!r)
            return true;
        const auto dx = std::max({left + r - x, x - (right - r), 0.0});
        const auto dy = std::max({top + r - y, y - (bottom - r), 0.0});
        return std::hypot(dx, dy) <= r;
    }
};

struct Frame
{
    Box bounds;
    uint32_t argb{};
    bool operator==(const Frame&) const = default;
};

[[nodiscard]] inline Frame Interpolate(const Frame& from, const Frame& to, double t) noexcept
{
    if (!(t > 0))
        return from;
    if (t >= 1)
        return to;
    const auto& a = from.bounds;
    const auto& b = to.bounds;
    return {{std::lerp(a.left, b.left, t), std::lerp(a.top, b.top, t), std::lerp(a.right, b.right, t),
             std::lerp(a.bottom, b.bottom, t), std::lerp(a.radius, b.radius, t)},
            MixArgb(from.argb, to.argb, t)};
}

// 无计时器。重定向在同一时间点取样，取消后固定在当时的显示值。
class Transition
{
  public:
    explicit Transition(Frame initial) noexcept : m_from(initial), m_to(initial) {}

    [[nodiscard]] Frame Sample(uint64_t nowUs) const noexcept
    {
        return Interpolate(m_from, m_to, Curve(Progress(nowUs, m_start, m_duration), m_decay));
    }

    [[nodiscard]] bool Active(uint64_t nowUs) const noexcept
    {
        return m_duration && m_from != m_to && Progress(nowUs, m_start, m_duration) < 1.0;
    }

    [[nodiscard]] bool Retarget(uint64_t nowUs, Frame target, uint32_t durationUs, uint32_t decay) noexcept
    {
        if (nowUs < m_start || !target.bounds.Valid() || !m_from.bounds.Valid() || decay > 32)
            return false;
        if (target == m_to && durationUs == m_duration && decay == m_decay)
            return true;
        m_from = durationUs ? Sample(nowUs) : target;
        m_start = nowUs;
        m_duration = durationUs;
        m_decay = decay;
        m_to = target;
        return true;
    }

    [[nodiscard]] bool Stop(uint64_t nowUs) noexcept
    {
        return Retarget(nowUs, Sample(nowUs), 0, 0);
    }

  private:
    Frame m_from, m_to;
    uint64_t m_start{};
    uint32_t m_duration{}, m_decay{};
};

// 系统合成侧的纯数值输入。独立取整两侧边缘，避免相邻区域因宽度取整产生缝隙。
struct PixelFrame
{
    int32_t left{}, top{}, right{}, bottom{}, radius{};
    uint32_t abgr{};
};

[[nodiscard]] inline bool SamplePixels(const Transition& motion, uint64_t nowUs, double scale,
                                       PixelFrame& output) noexcept
{
    const auto sample = motion.Sample(nowUs);
    const auto& box = sample.bounds;
    if (!box.Valid() || !(scale > 0) || !std::isfinite(scale))
        return false;
    const auto convert = [scale](double value, int32_t& result) {
        const double rounded = std::round(value * scale);
        if (!(rounded >= (std::numeric_limits<int32_t>::min)() && rounded <= (std::numeric_limits<int32_t>::max)()))
            return false;
        result = static_cast<int32_t>(rounded);
        return true;
    };
    PixelFrame frame;
    if (!convert(box.left, frame.left) || !convert(box.top, frame.top) || !convert(box.right, frame.right) ||
        !convert(box.bottom, frame.bottom) || !convert(box.Radius(), frame.radius))
        return false;
    const uint32_t c = sample.argb;
    frame.abgr = (c & 0xFF00FF00U) | ((c & 0xFFU) << 16) | ((c >> 16) & 0xFFU);
    output = frame;
    return true;
}
} // namespace gp::base::math
