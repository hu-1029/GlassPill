#include <gp/base/log/log.h>
#include <gp/engine/safety/guarded_call.h>

#include "property_writer.h"
#include "resolve_element.h"

#include <wil/result.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.Xaml.h>
#include <winrt/Windows.UI.h>

#include <chrono>
#include <cmath>
#include <format>
#include <utility>

namespace gp::engine::xaml::detail
{
namespace x = winrt::Windows::UI::Xaml;
namespace controls = x::Controls;
namespace foundation = winrt::Windows::Foundation;
namespace system = winrt::Windows::System;
using Object = foundation::IInspectable;
using Property = x::DependencyProperty;

struct ElementContext
{
    system::DispatcherQueue queue{nullptr};
    winrt::weak_ref<x::FrameworkElement> target;

    // 只做单次投递，不同步等待 UI，避免引擎与正在回放树的诊断线程相互等待。
    HRESULT Enqueue(std::function<void()> task) const noexcept
    try
    {
        const bool accepted = queue.TryEnqueue([task = std::move(task)]() noexcept {
            const auto hr = safety::GuardedCall("xaml.ui", task);
            if (FAILED(hr))
            {
                GP_LOG_WARN("xaml", "UI operation skipped: 0x{:08X}", static_cast<DWORD>(hr));
            }
        });
        return accepted ? S_OK : RO_E_CLOSED;
    }
    CATCH_RETURN()
};

void CaptureElementContext(ElementNode& node) noexcept
{
    (void)safety::GuardedCall("xaml.capture", [&]() -> HRESULT {
        Object instance{nullptr};
        RETURN_IF_FAILED(ResolveElement(node.handle, reinterpret_cast<::IInspectable**>(winrt::put_abi(instance))));
        const auto element = instance.try_as<x::FrameworkElement>();
        if (!element)
        {
            return S_FALSE;
        }
        auto context = std::make_shared<ElementContext>();
        context->target = winrt::make_weak(element);
        context->queue = system::DispatcherQueue::GetForCurrentThread();
        if (context->queue)
        {
            node.context = std::move(context);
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
        const auto original = element.ReadLocalValue(property);
        if (original == Property::UnsetValue())
        {
            return {true, {}};
        }
        return {false, std::make_shared<Object>(original)};
    }

    void SetValue(const PropertyValue& value) override
    {
        const auto element = Target();
        element.SetValue(Lookup(element, m_property), Box(value));
    }

    void SetLocalValue(const std::shared_ptr<void>& value) override
    {
        const auto element = Target();
        element.SetValue(Lookup(element, m_property), *std::static_pointer_cast<Object>(value));
    }

    void ClearValue() override
    {
        const auto element = Target();
        element.ClearValue(Lookup(element, m_property));
    }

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
        timer = context->queue.CreateTimer();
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
        (void)safety::GuardedCall("xaml.unobserve",
                                  [&] { return watch->context->Enqueue([item = watch] { item->Stop(); }); });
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
