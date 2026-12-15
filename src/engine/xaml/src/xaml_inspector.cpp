#include <gp/base/log/log.h>
#include <gp/engine/safety/guarded_call.h>
#include <gp/engine/xaml/inspector.h>

#include "element_context.h"

#include <wil/resource.h>
#include <wil/result.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace gp::engine::xaml
{
namespace
{
namespace x = winrt::Windows::UI::Xaml;
namespace controls = x::Controls;
namespace media = x::Media;
namespace shapes = x::Shapes;

double SafeFinite(double value, double fallback = 0.0) noexcept
{
    return std::isfinite(value) ? value : fallback;
}

base::config::Color FromWinRtColor(winrt::Windows::UI::Color color) noexcept
{
    return base::config::Color{color.R, color.G, color.B, color.A};
}

BrushSnapshot ReadBrush(const media::Brush& brush)
{
    BrushSnapshot snapshot;
    snapshot.type = winrt::get_class_name(brush).c_str();
    snapshot.opacity = SafeFinite(brush.Opacity(), 1.0);

    if (const auto solid = brush.try_as<media::SolidColorBrush>())
    {
        snapshot.color = FromWinRtColor(solid.Color());
    }
    else if (const auto acrylic = brush.try_as<media::AcrylicBrush>())
    {
        snapshot.color = FromWinRtColor(acrylic.TintColor());
        snapshot.fallbackColor = FromWinRtColor(acrylic.FallbackColor());
        snapshot.tintOpacity = SafeFinite(acrylic.TintOpacity(), 0.0);
        if (const auto luminosity = acrylic.TintLuminosityOpacity())
        {
            snapshot.tintLuminosityOpacity = SafeFinite(luminosity.Value(), 0.0);
        }
        snapshot.backgroundSource = acrylic.BackgroundSource() == media::AcrylicBackgroundSource::HostBackdrop
                                        ? L"HostBackdrop"
                                        : L"Backdrop";
    }
    else if (const auto gradient = brush.try_as<media::GradientBrush>())
    {
        if (const auto stops = gradient.GradientStops())
        {
            for (const auto& stop : stops)
            {
                snapshot.gradientStops.push_back(
                    GradientStopSnapshot{SafeFinite(stop.Offset(), 0.0), FromWinRtColor(stop.Color())});
            }
        }
    }
    else if (const auto composition = brush.try_as<media::XamlCompositionBrushBase>())
    {
        snapshot.fallbackColor = FromWinRtColor(composition.FallbackColor());
    }

    return snapshot;
}

media::Brush TryGetBackground(const x::FrameworkElement& element)
{
    if (const auto panel = element.try_as<controls::Panel>())
    {
        return panel.Background();
    }
    if (const auto border = element.try_as<controls::Border>())
    {
        return border.Background();
    }
    if (const auto control = element.try_as<controls::Control>())
    {
        return control.Background();
    }
    if (const auto presenter = element.try_as<controls::ContentPresenter>())
    {
        return presenter.Background();
    }
    return nullptr;
}

media::Brush TryGetFill(const x::FrameworkElement& element)
{
    if (const auto shape = element.try_as<shapes::Shape>())
    {
        return shape.Fill();
    }
    return nullptr;
}

struct LiveAttributes
{
    bool inspected = false;
    std::wstring name;
    double actualWidth = 0.0;
    double actualHeight = 0.0;
    double opacity = 1.0;
    std::wstring visibility;
    Thickness margin{};
    std::optional<BrushSnapshot> background;
    std::optional<BrushSnapshot> fill;
};

struct PendingItem
{
    size_t snapshotIndex = 0;
    std::shared_ptr<detail::ElementContext> context;
    LiveAttributes result;
};

struct ThreadBucket
{
    DWORD threadId = 0;
    std::shared_ptr<detail::UiDispatcher> dispatcher;
    std::vector<PendingItem> items;
    wil::unique_event done;
    std::atomic<bool> cancelled{false};
};

struct SignalOnDrop
{
    explicit SignalOnDrop(std::shared_ptr<ThreadBucket> target) : bucket(std::move(target)) {}

    std::shared_ptr<ThreadBucket> bucket;

    ~SignalOnDrop() noexcept
    {
        if (bucket && bucket->done)
        {
            bucket->done.SetEvent();
        }
    }
};

void InspectBucketOnUiThread(const std::shared_ptr<ThreadBucket>& bucket) noexcept
{
    if (!bucket || bucket->cancelled.load())
    {
        return;
    }

    for (auto& item : bucket->items)
    {
        if (bucket->cancelled.load())
        {
            return;
        }
        (void)safety::GuardedCall("xaml.inspect_element", [&]() -> HRESULT {
            const auto element = item.context ? item.context->target.get() : nullptr;
            if (!element)
            {
                return S_FALSE;
            }
            item.result.inspected = true;
            const auto liveName = element.Name();
            if (!liveName.empty())
            {
                item.result.name.assign(liveName.c_str(), liveName.size());
            }
            item.result.actualWidth = SafeFinite(element.ActualWidth(), 0.0);
            item.result.actualHeight = SafeFinite(element.ActualHeight(), 0.0);
            item.result.opacity = SafeFinite(element.Opacity(), 1.0);
            item.result.visibility = element.Visibility() == x::Visibility::Visible ? L"Visible" : L"Collapsed";
            const auto margin = element.Margin();
            item.result.margin = Thickness{SafeFinite(margin.Left, 0.0), SafeFinite(margin.Top, 0.0),
                                           SafeFinite(margin.Right, 0.0), SafeFinite(margin.Bottom, 0.0)};

            if (const auto background = TryGetBackground(element))
            {
                item.result.background = ReadBrush(background);
            }
            if (const auto fill = TryGetFill(element))
            {
                item.result.fill = ReadBrush(fill);
            }
            return S_OK;
        });
    }
}

void ApplyBucketResults(const ThreadBucket& bucket, std::vector<ElementSnapshot>& snapshots)
{
    for (const auto& item : bucket.items)
    {
        if (!item.result.inspected || item.snapshotIndex >= snapshots.size())
        {
            continue;
        }
        auto& target = snapshots[item.snapshotIndex];
        target.inspected = true;
        if (target.name.empty() && !item.result.name.empty())
        {
            target.name = item.result.name;
        }
        target.actualWidth = item.result.actualWidth;
        target.actualHeight = item.result.actualHeight;
        target.opacity = item.result.opacity;
        target.visibility = item.result.visibility;
        target.margin = item.result.margin;
        target.background = item.result.background;
        target.fill = item.result.fill;
    }
}
} // namespace

HRESULT InspectTree(const ElementMirror& mirror, std::vector<ElementSnapshot>& snapshots,
                    DWORD perThreadTimeoutMs) noexcept
try
{
    snapshots.clear();

    // 按 DFS 前序采集整棵镜像树，并用 visited 防止极端情况下出现环路死循环。
    std::vector<ElementHandle> stack = mirror.Roots();
    std::reverse(stack.begin(), stack.end());
    std::unordered_set<ElementHandle> visited;
    std::unordered_map<const detail::UiDispatcher*, std::shared_ptr<ThreadBucket>> bucketMap;
    std::vector<std::shared_ptr<ThreadBucket>> buckets;

    while (!stack.empty())
    {
        const ElementHandle handle = stack.back();
        stack.pop_back();
        if (!visited.insert(handle).second)
        {
            continue;
        }

        auto node = mirror.Find(handle);
        if (!node)
        {
            continue;
        }

        const size_t index = snapshots.size();
        ElementSnapshot snapshot;
        snapshot.handle = node->handle;
        snapshot.parent = node->parent;
        snapshot.threadId = node->threadId;
        snapshot.type = std::move(node->type);
        snapshot.name = std::move(node->name);
        snapshot.childCount = static_cast<uint32_t>(node->children.size());
        snapshot.children = std::move(node->children);
        if (const auto it = node->properties.find(L"Visibility"); it != node->properties.end())
        {
            snapshot.visibility = it->second;
        }

        for (auto it = snapshot.children.rbegin(); it != snapshot.children.rend(); ++it)
        {
            stack.push_back(*it);
        }

        snapshots.push_back(std::move(snapshot));

        if (node->context && node->context->dispatcher)
        {
            const auto* key = node->context->dispatcher.get();
            auto& bucket = bucketMap[key];
            if (!bucket)
            {
                bucket = std::make_shared<ThreadBucket>();
                bucket->threadId = node->context->threadId;
                bucket->dispatcher = node->context->dispatcher;
                bucket->done.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
                buckets.push_back(bucket);
            }
            bucket->items.push_back(PendingItem{index, std::move(node->context), {}});
        }
    }

    const DWORD currentThread = ::GetCurrentThreadId();
    std::vector<std::shared_ptr<ThreadBucket>> dispatched;
    dispatched.reserve(buckets.size());

    for (const auto& bucket : buckets)
    {
        if (bucket->threadId == currentThread)
        {
            InspectBucketOnUiThread(bucket);
            ApplyBucketResults(*bucket, snapshots);
            continue;
        }
        if (!bucket->done)
        {
            continue;
        }

        // 即使队列已关闭导致任务被丢弃，SignalOnDrop 析构也会立即唤醒等待线程。
        auto guard = std::make_shared<SignalOnDrop>(bucket);
        const HRESULT hr = bucket->dispatcher->RunOn(bucket->threadId, [bucket, guard = std::move(guard)]() noexcept {
            InspectBucketOnUiThread(bucket);
            if (bucket->done)
            {
                bucket->done.SetEvent();
            }
        });
        if (SUCCEEDED(hr))
        {
            dispatched.push_back(bucket);
        }
        else
        {
            GP_LOG_WARN("xaml", "Inspect dispatch skipped for thread {}: 0x{:08X}", bucket->threadId,
                        static_cast<DWORD>(hr));
        }
    }

    for (const auto& bucket : dispatched)
    {
        const DWORD waitResult = ::WaitForSingleObject(bucket->done.get(), perThreadTimeoutMs);
        if (waitResult == WAIT_OBJECT_0)
        {
            ApplyBucketResults(*bucket, snapshots);
        }
        else
        {
            bucket->cancelled.store(true);
            GP_LOG_WARN("xaml", "Inspect wait timed out or failed on thread {} (wait={})", bucket->threadId,
                        waitResult);
        }
    }

    return S_OK;
}
CATCH_RETURN()
} // namespace gp::engine::xaml
