#include <gp/base/log/log.h>
#include <gp/engine/runtime/unload_scope.h>
#include <gp/engine/safety/guarded_call.h>
#include <gp/engine/xaml/element_backdrop.h>

#include "element_context.h"
#include "property_writer.h"
#include "resolve_element.h"
#include "transition.h"
#include "ui_dispatcher.h"
#include "xaml_animation.h"

#include <wil/result.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Input.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <utility>
#include <windows.ui.xaml.hosting.desktopwindowxamlsource.h>

namespace gp::engine::xaml::detail
{
namespace x = winrt::Windows::UI::Xaml;
namespace controls = x::Controls;
namespace foundation = winrt::Windows::Foundation;
namespace system = winrt::Windows::System;
using Object = foundation::IInspectable;
using Property = x::DependencyProperty;

void CaptureElementContext(ElementNode& node, IInspectable* target) noexcept
{
    (void)safety::GuardedCall("xaml.capture", [&]() -> HRESULT {
        Object instance{nullptr};
        if (target)
        {
            winrt::copy_from_abi(instance, target);
        }
        else
        {
            RETURN_IF_FAILED(ResolveElement(node.handle, reinterpret_cast<::IInspectable**>(winrt::put_abi(instance))));
        }
        const auto element = instance.try_as<x::FrameworkElement>();
        if (!element)
        {
            if (const auto source = instance.try_as<IDesktopWindowXamlSourceNative>())
            {
                (void)source->get_WindowHandle(&node.hostWindow);
            }
            return S_FALSE;
        }
        auto context = std::make_shared<ElementContext>();
        context->target = winrt::make_weak(element);
        context->threadId = node.threadId;
        if (const auto queue = system::DispatcherQueue::GetForCurrentThread())
        {
            context->dispatcher = UiDispatcher::Bind(
                node.threadId, winrt::get_abi(queue), [queue, id = node.threadId](UiDispatcher::Task task) {
                    return queue.TryEnqueue([id, task = std::move(task)]() noexcept {
                        if (::GetCurrentThreadId() == id)
                        {
                            task();
                        }
                        else
                        {
                            GP_LOG_WARN("xaml", "Discarded UI batch for wrong thread {}", id);
                        }
                    });
                });
            node.context = std::move(context);
        }
        else
        {
            GP_LOG_WARN("xaml", "No dispatcher on UI thread {}", node.threadId);
        }

        // 在 UI 线程采集常用标量，匹配过程绝不跨线程读取依赖对象。
        auto& properties = node.properties;
        properties[L"Visibility"] = element.Visibility() == x::Visibility::Visible ? L"Visible" : L"Collapsed";
        properties[L"Opacity"] = std::format(L"{}", element.Opacity());
        properties[L"Width"] = std::format(L"{}", element.Width());
        properties[L"Height"] = std::format(L"{}", element.Height());
        properties[L"IsHitTestVisible"] = element.IsHitTestVisible() ? L"True" : L"False";
        constexpr const wchar_t* alignments[]{L"Left", L"Center", L"Right", L"Stretch"};
        const auto alignment = static_cast<size_t>(element.HorizontalAlignment());
        if (alignment < std::size(alignments))
        {
            properties[L"HorizontalAlignment"] = alignments[alignment];
        }
        if (const auto tag = element.Tag().try_as<foundation::IPropertyValue>();
            tag && tag.Type() == foundation::PropertyType::String)
        {
            properties[L"Tag"] = tag.GetString().c_str();
        }
        properties[L"AutomationProperties.AutomationId"] =
            x::Automation::AutomationProperties::GetAutomationId(element).c_str();
        return S_OK;
    });
}

namespace
{
template <typename T> Property ContainerProperty(PropertyId id)
{
    switch (id)
    {
    case PropertyId::Padding:
        return T::PaddingProperty();
    case PropertyId::BorderThickness:
        return T::BorderThicknessProperty();
    case PropertyId::BorderBrush:
        return T::BorderBrushProperty();
    case PropertyId::CornerRadius:
        return T::CornerRadiusProperty();
    default:
        return nullptr;
    }
}

Property Lookup(const x::FrameworkElement& element, PropertyId id)
{
    switch (id)
    {
    case PropertyId::Opacity:
        return x::UIElement::OpacityProperty();
    case PropertyId::Visibility:
        return x::UIElement::VisibilityProperty();
    case PropertyId::Margin:
        return x::FrameworkElement::MarginProperty();
    case PropertyId::Width:
        return x::FrameworkElement::WidthProperty();
    case PropertyId::Height:
        return x::FrameworkElement::HeightProperty();
    case PropertyId::HorizontalAlignment:
        return x::FrameworkElement::HorizontalAlignmentProperty();
    case PropertyId::Fill:
        if (element.try_as<x::Shapes::Shape>())
        {
            return x::Shapes::Shape::FillProperty();
        }
        return nullptr;
    case PropertyId::Background:
        if (element.try_as<controls::Panel>())
        {
            return controls::Panel::BackgroundProperty();
        }
        if (element.try_as<controls::Border>())
        {
            return controls::Border::BackgroundProperty();
        }
        if (element.try_as<controls::Control>())
        {
            return controls::Control::BackgroundProperty();
        }
        if (element.try_as<controls::ContentPresenter>())
        {
            return controls::ContentPresenter::BackgroundProperty();
        }
        return nullptr;
    default:
        if (element.try_as<controls::Border>())
        {
            return ContainerProperty<controls::Border>(id);
        }
        if (element.try_as<controls::Grid>())
        {
            return ContainerProperty<controls::Grid>(id);
        }
        if (element.try_as<controls::StackPanel>())
        {
            return ContainerProperty<controls::StackPanel>(id);
        }
        if (element.try_as<controls::RelativePanel>())
        {
            return ContainerProperty<controls::RelativePanel>(id);
        }
        if (element.try_as<controls::Control>())
        {
            return ContainerProperty<controls::Control>(id);
        }
        if (element.try_as<controls::ContentPresenter>())
        {
            return ContainerProperty<controls::ContentPresenter>(id);
        }
        return nullptr;
    }
}

winrt::Windows::UI::Color ToColor(base::config::Color color)
{
    return {color.a, color.r, color.g, color.b};
}

Object Box(const PropertyValue& value)
{
    return std::visit(
        [](const auto& item) -> Object {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, base::config::Color>)
            {
                return x::Media::SolidColorBrush(ToColor(item));
            }
            else if constexpr (std::is_same_v<T, HostBackdropAcrylicSpec>)
            {
                x::Media::AcrylicBrush brush;
                brush.BackgroundSource(x::Media::AcrylicBackgroundSource::HostBackdrop);
                brush.TintColor(ToColor(item.tint));
                brush.TintOpacity(item.tintOpacity);
                brush.TintLuminosityOpacity(
                    winrt::box_value(item.luminosityOpacity).template as<foundation::IReference<double>>());
                return brush;
            }
            else if constexpr (std::is_same_v<T, bool>)
            {
                return winrt::box_value(item ? x::Visibility::Visible : x::Visibility::Collapsed);
            }
            else if constexpr (std::is_same_v<T, int32_t>)
            {
                return winrt::box_value(static_cast<x::HorizontalAlignment>(item));
            }
            else if constexpr (std::is_same_v<T, CornerRadius>)
            {
                return winrt::box_value(
                    x::CornerRadius{item.topLeft, item.topRight, item.bottomRight, item.bottomLeft});
            }
            else if constexpr (std::is_same_v<T, Thickness>)
            {
                return winrt::box_value(x::Thickness{item.left, item.top, item.right, item.bottom});
            }
            else
            {
                return winrt::box_value(item);
            }
        },
        value);
}

class XamlBinding final : public PropertyBinding
{
  public:
    XamlBinding(std::shared_ptr<ElementContext> context, PropertyId property)
        : m_context(std::move(context)), m_property(property)
    {
    }

  private:
    HRESULT Run(std::function<void()> task) override
    {
        return m_context->Enqueue(std::move(task));
    }

    x::FrameworkElement Target() const
    {
        auto element = m_context->target.get();
        THROW_HR_IF(RO_E_CLOSED, !element);
        return element;
    }

    Original ReadLocalValue() override
    {
        const auto element = Target();
        const auto property = Lookup(element, m_property);
        THROW_HR_IF(E_NOINTERFACE, !property);
        // 上次还原可能尚在过渡，先落实原值，避免把临时画刷或中间布局保存为新快照。
        StopTransition(element, m_property, true);
        if (m_property == PropertyId::Width)
        {
            m_autoWidth = element.ActualWidth();
        }
        const auto original = element.ReadLocalValue(property);
        if (original == Property::UnsetValue())
        {
            return {true, {}};
        }
        return {false, std::make_shared<Object>(original)};
    }

    void Change(const Object& value, bool unset, TransitionSpec transition)
    {
        const auto element = Target();
        ChangeValue(element, m_property, Lookup(element, m_property), value, unset, transition, m_autoWidth);
    }

    void SetValue(const PropertyValue& value, TransitionSpec transition) override
    {
        Change(Box(value), false, transition);
    }

    void SetLocalValue(const std::shared_ptr<void>& value, TransitionSpec transition) override
    {
        Change(*std::static_pointer_cast<Object>(value), false, transition);
    }

    void ClearValue(TransitionSpec transition) override
    {
        Change(nullptr, true, transition);
    }

    void CancelAnimation() override
    {
        if (const auto element = m_context->target.get())
        {
            StopTransition(element, m_property, false);
        }
    }

    double m_autoWidth = 0;

    std::shared_ptr<ElementContext> m_context;
    PropertyId m_property;
};

struct BoundsWatch : std::enable_shared_from_this<BoundsWatch>
{
    std::shared_ptr<ElementContext> context;
    ElementHandle handle = 0;
    RuleEngine::BoundsCallback callback;
    std::atomic<bool> stopped{false};
    system::DispatcherQueueTimer timer{nullptr};
    winrt::event_token size{};
    winrt::event_token layout{};
    std::optional<RECT> last;

    void Schedule()
    {
        if (!stopped.load() && !timer.IsRunning())
        {
            timer.Start();
        }
    }

    void Measure()
    {
        const auto element = context->target.get();
        if (stopped.load() || !element)
        {
            return;
        }
        const auto rect = element.TransformToVisual(nullptr).TransformBounds(
            {0, 0, static_cast<float>(element.ActualWidth()), static_cast<float>(element.ActualHeight())});
        const RECT dip{static_cast<LONG>(std::floor(rect.X)), static_cast<LONG>(std::floor(rect.Y)),
                       static_cast<LONG>(std::ceil(rect.X + rect.Width)),
                       static_cast<LONG>(std::ceil(rect.Y + rect.Height))};
        if (!last || last->left != dip.left || last->top != dip.top || last->right != dip.right ||
            last->bottom != dip.bottom)
        {
            last = dip;
            callback(handle, dip);
        }
    }

    void Start()
    {
        const auto element = context->target.get();
        if (stopped.load() || !element)
        {
            return;
        }
        timer = system::DispatcherQueue::GetForCurrentThread().CreateTimer();
        timer.Interval(std::chrono::milliseconds(16));
        timer.IsRepeating(false);
        timer.Tick([weak = weak_from_this()](auto&&, auto&&) noexcept {
            if (const auto watch = weak.lock())
            {
                (void)safety::GuardedCall("xaml.bounds", [&] { watch->Measure(); });
            }
        });
        const auto schedule = [weak = weak_from_this()](auto&&, auto&&) noexcept {
            if (const auto watch = weak.lock())
            {
                (void)safety::GuardedCall("xaml.layout", [&] { watch->Schedule(); });
            }
        };
        size = element.SizeChanged(schedule);
        layout = element.LayoutUpdated(schedule);
        Schedule();
    }

    void Stop()
    {
        if (const auto element = context->target.get())
        {
            if (size.value)
            {
                element.SizeChanged(size);
            }
            if (layout.value)
            {
                element.LayoutUpdated(layout);
            }
        }
        if (timer)
        {
            timer.Stop();
        }
    }
};

struct BoundsToken
{
    std::shared_ptr<BoundsWatch> watch = std::make_shared<BoundsWatch>();
    ~BoundsToken() noexcept
    {
        watch->stopped.store(true);
        const auto hr = safety::GuardedCall("xaml.unobserve",
                                            [&] { return watch->context->Enqueue([item = watch] { item->Stop(); }); });
        runtime::UnloadScope::Fail(hr);
    }
};

class XamlWriter final : public IPropertyWriter
{
  public:
    std::shared_ptr<PropertyBinding> Open(const ElementNode& node, PropertyId property) override
    {
        if (!node.context)
        {
            return {};
        }
        return std::make_shared<XamlBinding>(node.context, property);
    }

    std::shared_ptr<void> Observe(const ElementNode& node, RuleEngine::BoundsCallback callback) override
    {
        if (!node.context)
        {
            return {};
        }
        auto token = std::make_shared<BoundsToken>();
        auto& watch = token->watch;
        watch->context = node.context;
        watch->handle = node.handle;
        watch->callback = std::move(callback);
        THROW_IF_FAILED(node.context->Enqueue([watch] { watch->Start(); }));
        return token;
    }
};
} // namespace

std::unique_ptr<IPropertyWriter> MakePropertyWriter()
{
    return std::make_unique<XamlWriter>();
}
} // namespace gp::engine::xaml::detail

namespace gp::engine::xaml
{
struct ElementBackdrop::Impl
{
    std::shared_ptr<detail::ElementContext> source;
    detail::controls::Canvas canvas{nullptr};
    detail::controls::Border border{nullptr};
    std::shared_ptr<detail::BoundsWatch> watch;
    FailureCallback failure;
    winrt::event_token entered{};
    winrt::event_token exited{};
    bool initial = true;

    void Attach(ElementHandle handle, RuleEngine::BoundsCallback bounds, const HoverCallback& hover,
                const std::shared_ptr<detail::ElementContext>& container)
    {
        const auto target = source->target.get();
        THROW_HR_IF(RO_E_CLOSED, !target);
        // UI 任务执行前元素可能已被虚拟化列表回收。确认仍属同一分支，不能向过期宿主插入衬底。
        const auto anchor = container ? container->target.get() : target;
        THROW_HR_IF(RO_E_CLOSED, !anchor);
        using Tree = detail::x::Media::VisualTreeHelper;
        if (container)
        {
            auto parent = Tree::GetParent(target);
            while (parent && parent != anchor)
            {
                parent = Tree::GetParent(parent);
            }
            THROW_HR_IF(E_NOT_SET, !parent);
        }
        const auto grid = Tree::GetParent(anchor).try_as<detail::controls::Grid>();
        THROW_HR_IF(E_NOINTERFACE, !grid);
        uint32_t index = 0;
        THROW_HR_IF(E_NOT_SET, !grid.Children().IndexOf(anchor, index));

        // Canvas 的期望宽度为零。图标区可以自然伸缩，不会把上一次的衬底宽度再次算进内容。
        canvas = detail::controls::Canvas();
        canvas.IsHitTestVisible(false);
        detail::controls::Grid::SetColumnSpan(canvas,
                                              static_cast<int32_t>(std::max(1U, grid.ColumnDefinitions().Size())));
        detail::controls::Grid::SetRowSpan(canvas, static_cast<int32_t>(std::max(1U, grid.RowDefinitions().Size())));
        border = detail::controls::Border();
        border.Opacity(0);
        canvas.Children().Append(border);
        grid.Children().InsertAt(index, canvas);

        watch = std::make_shared<detail::BoundsWatch>();
        watch->handle = handle;
        watch->callback = std::move(bounds);
        watch->context = std::make_shared<detail::ElementContext>();
        watch->context->target = winrt::make_weak(border.as<detail::x::FrameworkElement>());
        watch->Start();
        if (hover)
        {
            entered = target.PointerEntered(
                [hover](auto&&, auto&&) noexcept { (void)safety::GuardedCall("xaml.enter", [&] { hover(true); }); });
            exited = target.PointerExited(
                [hover](auto&&, auto&&) noexcept { (void)safety::GuardedCall("xaml.exit", [&] { hover(false); }); });
        }
    }

    void Apply(std::span<const PropertyAction> actions, TransitionSpec transition)
    {
        if (!border)
        {
            return;
        }
        for (auto action : actions)
        {
            const auto id = action.property;
            const auto property = detail::Lookup(border, id);
            if (!property)
            {
                continue;
            }
            if (id == PropertyId::Margin)
            {
                const auto origin = canvas.TransformToVisual(nullptr).TransformPoint({0, 0});
                auto& margin = std::get<Thickness>(action.value);
                margin.left -= origin.X;
                margin.top -= origin.Y;
            }
            const auto spec = initial && id != PropertyId::Opacity ? TransitionSpec{} : transition;
            detail::ChangeValue(border, id, property, detail::Box(action.value), false,
                                id == PropertyId::Height ? spec : detail::ForProperty(id, spec), 0);
        }
        if (std::ranges::find(actions, PropertyId::Width, &PropertyAction::property) != actions.end())
        {
            initial = false;
        }
    }

    void Detach()
    {
        if (watch)
        {
            watch->stopped.store(true);
            watch->Stop();
            watch.reset();
        }
        if (const auto target = source->target.get())
        {
            if (entered.value)
            {
                target.PointerEntered(entered);
            }
            if (exited.value)
            {
                target.PointerExited(exited);
            }
        }
    }

    void Erase()
    {
        if (border)
        {
            // 移除可能早于宽度、画刷和圆角动画结束，不能依赖脱树后的 Completed 释放对象。
            detail::CancelElementTransitions(border);
        }
        if (canvas)
        {
            const auto parent = detail::x::Media::VisualTreeHelper::GetParent(canvas).try_as<detail::controls::Grid>();
            uint32_t index = 0;
            if (parent && parent.Children().IndexOf(canvas, index))
            {
                parent.Children().RemoveAt(index);
            }
        }
    }
};

ElementBackdrop::~ElementBackdrop() noexcept
{
    Remove();
}

HRESULT ElementBackdrop::Bind(const ElementNode& source, RuleEngine::BoundsCallback bounds, HoverCallback hover,
                              FailureCallback failure, const ElementNode* container) noexcept
try
{
    RETURN_HR_IF(E_INVALIDARG, !source.context || !bounds || m_impl);
    RETURN_HR_IF(E_INVALIDARG,
                 container && (!container->context || container->context->threadId != source.context->threadId));
    auto state = std::make_shared<Impl>();
    state->source = source.context;
    state->failure = std::move(failure);
    RETURN_IF_FAILED(
        source.context->Enqueue([state, handle = source.handle, bounds = std::move(bounds), hover = std::move(hover),
                                 anchor = container ? container->context : nullptr]() mutable {
            const auto hr =
                safety::GuardedCall("xaml.backdrop", [&] { state->Attach(handle, std::move(bounds), hover, anchor); });
            if (FAILED(hr))
            {
                if (state->failure)
                {
                    state->failure(hr);
                }
                state->Erase();
                state->Detach();
                state->border = nullptr;
                GP_LOG_WARN("xaml", "Backdrop unavailable on element {}: 0x{:08X}", handle, static_cast<DWORD>(hr));
            }
        }));
    m_impl = std::move(state);
    return S_OK;
}
CATCH_RETURN()

HRESULT ElementBackdrop::Update(std::span<const PropertyAction> actions, TransitionSpec transition) noexcept
try
{
    RETURN_HR_IF(E_NOT_VALID_STATE, !m_impl);
    return m_impl->source->Enqueue(
        [state = m_impl, values = std::vector<PropertyAction>(actions.begin(), actions.end()), transition] {
            const auto hr = safety::GuardedCall("xaml.backdrop.update", [&] { state->Apply(values, transition); });
            if (FAILED(hr) && state->failure)
            {
                state->failure(hr);
            }
        });
}
CATCH_RETURN()

void ElementBackdrop::Remove(TransitionSpec transition) noexcept
{
    if (auto state = std::exchange(m_impl, {}))
    {
        const auto hr = safety::GuardedCall("xaml.backdrop.remove", [&] {
            return state->source->Enqueue([state, transition] {
                const auto detached = safety::GuardedCall("xaml.backdrop.detach", [&] { state->Detach(); });
                if (transition.durationMs && state->border)
                {
                    const auto fade = safety::GuardedCall("xaml.backdrop.fade", [&] {
                        // 跟随实际动画结束移除；禁用动效或无法创建动画时立即清理。
                        detail::ChangeValue(state->border, PropertyId::Opacity, detail::x::UIElement::OpacityProperty(),
                                            winrt::box_value(0.0), false, transition, 0, [state] { state->Erase(); });
                    });
                    if (SUCCEEDED(fade))
                    {
                        return;
                    }
                }
                state->Erase();
                THROW_IF_FAILED(detached);
            });
        });
        runtime::UnloadScope::Fail(hr);
    }
}
} // namespace gp::engine::xaml
