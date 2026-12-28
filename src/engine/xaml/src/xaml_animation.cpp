#include <gp/base/core/win32.h>

// Win32 的函数式宏会吞掉 IStoryboard::GetCurrentTime 的 ABI 输出参数。
// 仅在本翻译单元、首次引入 WinRT 投影前解除宏定义。
#undef GetCurrentTime

#include <gp/base/log/log.h>
#include <gp/engine/safety/guarded_call.h>

#include "transition.h"
#include "xaml_animation.h"

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Xaml.Media.Animation.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.h>

#include <map>
#include <memory>
#include <utility>

namespace gp::engine::xaml::detail
{
namespace
{
namespace x = winrt::Windows::UI::Xaml;
namespace media = x::Media;
namespace animation = media::Animation;
namespace system = winrt::Windows::System;
using Color = winrt::Windows::UI::Color;
using Object = winrt::Windows::Foundation::IInspectable;
using Clock = std::chrono::steady_clock;
using Key = std::pair<uintptr_t, PropertyId>;

struct Transition;
// 还原动画可能比规则绑定长寿。以实际元素和属性为键，重建绑定也能打断前一次动画。
// 所有 WinRT 动画对象均留在创建它们的 UI 线程，回调只持有弱引用。
thread_local std::map<Key, std::shared_ptr<Transition>> g_active;

Key MakeKey(const x::FrameworkElement& element, PropertyId id) noexcept
{
    return {reinterpret_cast<uintptr_t>(winrt::get_abi(element)), id};
}

struct Destination
{
    x::FrameworkElement element;
    x::DependencyProperty property;
    Object value;
    bool unset;

    void Apply() const
    {
        if (unset)
        {
            element.ClearValue(property);
        }
        else
        {
            element.SetValue(property, value);
        }
    }
};

Color BrushColor(const Object& brush)
{
    if (!brush)
    {
        return {};
    }
    if (const auto solid = brush.try_as<media::SolidColorBrush>())
    {
        return solid.Color();
    }
    if (const auto acrylic = brush.try_as<media::AcrylicBrush>())
    {
        return acrylic.TintColor();
    }
    if (const auto gradient = brush.try_as<media::GradientBrush>())
    {
        const auto stops = gradient.GradientStops();
        if (stops && stops.Size())
        {
            return stops.GetAt(0).Color();
        }
    }
    if (const auto composition = brush.try_as<media::XamlCompositionBrushBase>())
    {
        return composition.FallbackColor();
    }
    return {};
}

struct Transition : std::enable_shared_from_this<Transition>
{
    Transition(Key target, const Destination& destination, TransitionSpec transition)
        : key(target), end(destination), spec(transition)
    {
    }

    Key key;
    Destination end;
    TransitionSpec spec;
    animation::Storyboard storyboard{nullptr};
    system::DispatcherQueueTimer timer{nullptr};
    bool temporary = false;
    bool stopped = false;
    std::function<void()> completed;

    void Stop(bool finish)
    {
        if (stopped)
        {
            return;
        }
        stopped = true;
        g_active.erase(key);
        (void)safety::GuardedCall("xaml.stop", [&] {
            if (storyboard)
            {
                storyboard.Stop();
            }
            if (timer)
            {
                timer.Stop();
            }
        });
        if (finish && temporary)
        {
            end.Apply();
        }
        if (finish && completed)
        {
            completed();
        }
    }

    void Complete() noexcept
    {
        (void)safety::GuardedCall("xaml.complete", [&] { Stop(true); });
    }

    template <typename Timeline, typename T>
    void Begin(const x::DependencyObject& target, const wchar_t* path, T from, T to)
    {
        Timeline track;
        track.From(winrt::box_value(from).template as<winrt::Windows::Foundation::IReference<T>>());
        track.To(winrt::box_value(to).template as<winrt::Windows::Foundation::IReference<T>>());
        track.Duration(x::DurationHelper::FromTimeSpan(Duration(spec)));
        track.EnableDependentAnimation(true);
        if (spec.easing != TransitionSpec::Easing::Linear)
        {
            animation::CubicEase ease;
            ease.EasingMode(spec.easing == TransitionSpec::Easing::Decelerate ? animation::EasingMode::EaseOut
                                                                              : animation::EasingMode::EaseIn);
            track.EasingFunction(ease);
        }
        animation::Storyboard::SetTarget(track, target);
        animation::Storyboard::SetTargetProperty(track, path);
        storyboard = animation::Storyboard();
        storyboard.Children().Append(track);
        storyboard.Completed([weak = weak_from_this()](auto&&, auto&&) noexcept {
            if (const auto current = weak.lock())
            {
                current->Complete();
            }
        });
        storyboard.Begin();
    }

    void Brush(Color from, const Object& destination)
    {
        // 不在共享资源或原值对象上开启动画，完成时再交还原画刷身份。
        const auto to = BrushColor(destination);
        temporary = true;
        if (const auto acrylic = destination ? destination.try_as<media::AcrylicBrush>() : media::AcrylicBrush{nullptr})
        {
            media::AcrylicBrush brush;
            brush.BackgroundSource(acrylic.BackgroundSource());
            brush.TintOpacity(acrylic.TintOpacity());
            brush.TintLuminosityOpacity(acrylic.TintLuminosityOpacity());
            brush.FallbackColor(acrylic.FallbackColor());
            brush.Opacity(acrylic.Opacity());
            brush.TintColor(from);
            end.element.SetValue(end.property, brush);
            Begin<animation::ColorAnimation>(brush, L"TintColor", from, to);
        }
        else
        {
            media::SolidColorBrush brush(from);
            end.element.SetValue(end.property, brush);
            Begin<animation::ColorAnimation>(brush, L"Color", from, to);
        }
    }

    template <typename T> void Layout(const Object& before, T from, T to)
    {
        temporary = true;
        end.element.SetValue(end.property, before);
        timer = system::DispatcherQueue::GetForCurrentThread().CreateTimer();
        timer.Interval(std::chrono::milliseconds(std::min<uint32_t>(16, spec.durationMs)));
        timer.IsRepeating(true);
        timer.Tick([weak = weak_from_this(), start = Clock::now(), from, to](auto&&, auto&&) noexcept {
            const auto current = weak.lock();
            if (!current || current->stopped)
            {
                return;
            }
            const auto hr = safety::GuardedCall("xaml.layout_frame", [&] {
                const auto elapsed = std::chrono::duration_cast<Ticks>(Clock::now() - start);
                if (elapsed >= Duration(current->spec))
                {
                    current->Stop(true);
                    return;
                }
                const auto frame = Interpolate(from, to, Progress(current->spec, elapsed));
                current->end.element.SetValue(current->end.property, winrt::box_value(frame));
            });
            if (FAILED(hr))
            {
                current->Complete();
            }
        });
        timer.Start();
    }
};
} // namespace

void StopTransition(const x::FrameworkElement& element, PropertyId id, bool finish)
{
    if (const auto it = g_active.find(MakeKey(element, id)); it != g_active.end())
    {
        const auto current = it->second;
        current->Stop(finish);
    }
}

void CancelElementTransitions(const x::FrameworkElement& element)
{
    // 即将移出树的自建衬底不再需要最终值。Stop 可能重入，跨调用只持有动画的强引用。
    const auto first = MakeKey(element, PropertyId{});
    auto it = g_active.lower_bound(first);
    while (it != g_active.end() && it->first.first == first.first)
    {
        const auto key = it->first;
        {
            const auto current = it->second;
            current->Stop(false);
        }
        it = g_active.upper_bound(key);
    }
}

void ChangeValue(const x::FrameworkElement& element, PropertyId id, const x::DependencyProperty& property,
                 const Object& value, bool unset, TransitionSpec spec, double autoWidth,
                 std::function<void()> completed)
{
    const Destination end{element, property, value, unset};
    if (!spec.durationMs)
    {
        StopTransition(element, id, false);
        end.Apply();
        if (completed)
        {
            completed();
        }
        return;
    }

    // Stop 会撤掉动画值，必须先读取当前帧，尤其不能只保留随后会变色的画刷引用。
    const auto hr = safety::GuardedCall("xaml.animate", [&] {
        const auto before = element.GetValue(property);
        const bool brush = id == PropertyId::Fill || id == PropertyId::Background || id == PropertyId::BorderBrush;
        const auto color = brush ? BrushColor(before) : Color{};
        const double actualWidth = id == PropertyId::Width ? element.ActualWidth() : 0;
        StopTransition(element, id, false);

        // 先解析 ClearValue 后的样式值。数字属性直接以最终本地状态为动画基值。
        end.Apply();
        const auto after = element.GetValue(property);
        // 先落实本地值。起点已是终点时省去动画和计时器，保留显式完成回调的时间语义。
        const auto start = [&] {
            const auto key = MakeKey(element, id);
            auto current = std::make_shared<Transition>(key, end, spec);
            current->completed = completed;
            g_active.emplace(key, current);
            return current;
        };
        const auto layout = [&]<typename T>() {
            const auto from = winrt::unbox_value<T>(before);
            const auto to = winrt::unbox_value<T>(after);
            if (completed || from != to)
            {
                start()->Layout(before, from, to);
            }
        };
        if (brush)
        {
            // 画刷即使色值相同，材质、透明度和对象身份也可能不同。
            start()->Brush(color, after);
        }
        else if (id == PropertyId::Margin)
        {
            layout.template operator()<x::Thickness>();
        }
        else if (id == PropertyId::CornerRadius)
        {
            layout.template operator()<x::CornerRadius>();
        }
        else
        {
            const auto from = winrt::unbox_value<double>(before);
            const auto to = winrt::unbox_value<double>(after);
            if (!completed && from == to)
            {
                return;
            }
            const bool width = id == PropertyId::Width;
            // Auto 在依赖属性中为 NaN，动画端点使用布局实测宽度。
            start()->Begin<animation::DoubleAnimation>(element,
                                                       width                      ? L"Width"
                                                       : id == PropertyId::Height ? L"Height"
                                                                                  : L"Opacity",
                                                       width && std::isnan(from) ? actualWidth : from,
                                                       width && std::isnan(to) ? autoWidth : to);
        }
    });
    if (FAILED(hr))
    {
        GP_LOG_WARN("xaml", "Animation unavailable for property {}: 0x{:08X}", static_cast<int>(id),
                    static_cast<DWORD>(hr));
        StopTransition(element, id, false);
        end.Apply();
        if (completed)
        {
            completed();
        }
    }
}
} // namespace gp::engine::xaml::detail
