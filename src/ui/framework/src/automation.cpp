#include "automation.h"

#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/controls/check_box.h>
#include <gp/ui/framework/controls/color_picker.h>
#include <gp/ui/framework/controls/combo_box.h>
#include <gp/ui/framework/controls/effect_preview.h>
#include <gp/ui/framework/controls/info_bar.h>
#include <gp/ui/framework/controls/navigation_view.h>
#include <gp/ui/framework/controls/number_box.h>
#include <gp/ui/framework/controls/settings_expander.h>
#include <gp/ui/framework/controls/slider.h>
#include <gp/ui/framework/controls/text_block.h>
#include <gp/ui/framework/dpi.h>

#include "control_text.h"

#include <wil/result.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <wrl.h>

namespace gp::ui::framework
{
namespace
{
using Simple = IRawElementProviderSimple;
using Fragment = IRawElementProviderFragment;
using Root = IRawElementProviderFragmentRoot;
using Microsoft::WRL::Make;
template <class... Interfaces>
using ComObject =
    Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, Interfaces...>;
constexpr size_t kSelf = std::wstring_view::npos;

template <class T> HRESULT Write(T* out, T value) noexcept
{
    if (!out)
        return E_POINTER;
    *out = value;
    return S_OK;
}

HRESULT String(std::wstring_view text, BSTR* out) noexcept
{
    if (!out)
        return E_POINTER;
    *out = ::SysAllocStringLen(text.data(), static_cast<UINT>(text.size()));
    return *out ? S_OK : E_OUTOFMEMORY;
}

HRESULT Array(VARTYPE type, void* data, ULONG count, SAFEARRAY** out) noexcept
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    auto* array = ::SafeArrayCreateVector(type, 0, count);
    if (!array)
        return E_OUTOFMEMORY;
    for (LONG i = 0; i < static_cast<LONG>(count); ++i)
    {
        void* value = data;
        if (type == VT_R8)
            value = static_cast<double*>(data) + i;
        if (type == VT_I4)
            value = static_cast<int*>(data) + i;
        const auto hr = ::SafeArrayPutElement(array, &i, value);
        if (FAILED(hr))
        {
            ::SafeArrayDestroy(array);
            return hr;
        }
    }
    *out = array;
    return S_OK;
}
} // namespace

// 控件由 UI 线程独占。COM 按 STA 调度调用，弱令牌避免外部引用延长窗口和控件的寿命。
// 单选组、下拉框只绘制行，不创建 Element；同一令牌加行号即可标识虚拟子项。
struct AutomationNode
{
    Element* element;
    size_t item;
    std::weak_ptr<int> token;

    explicit AutomationNode(Element& target, size_t index = kSelf) : element(&target), item(index)
    {
        static std::atomic<int> next{1};
        if (!target.m_automationId)
            target.m_automationId = std::make_shared<int>(next.fetch_add(1));
        token = target.m_automationId;
    }
    template <class T> T* As() const noexcept
    {
        return dynamic_cast<T*>(element);
    }
    HWND Window() const noexcept
    {
        return element->Window();
    }
    bool IsRoot() const noexcept
    {
        return item == kSelf && !element->Parent();
    }
    bool Visible() const noexcept
    {
        for (auto* p = element; p; p = p->Parent())
            if (!p->Visible())
                return false;
        return true;
    }
    HRESULT Ready(bool action = false) const noexcept
    {
        if (token.expired() || !Visible())
            return UIA_E_ELEMENTNOTAVAILABLE;
        return action && !element->Enabled() ? UIA_E_ELEMENTNOTENABLED : S_OK;
    }

    size_t Count() const noexcept
    {
        if (auto* combo = As<ComboBox>())
            return combo->m_items.size();
        if (auto* radio = As<RadioButtons>())
            return radio->m_items.size();
        return 0;
    }
    size_t Selected() const noexcept
    {
        if (auto* combo = As<ComboBox>())
            return combo->Selected();
        return As<RadioButtons>()->Selected();
    }
    HRESULT Select() const
    {
        if (auto* combo = As<ComboBox>())
            return combo->Select(item);
        return As<RadioButtons>()->Select(item);
    }
    void Invoke() const
    {
        As<Control>()->Invoke(nullptr);
    }
    std::wstring_view Name(std::wstring& storage) const noexcept
    {
        if (item != kSelf)
        {
            if (auto* combo = As<ComboBox>())
                return combo->m_items[item];
            return As<RadioButtons>()->m_items[item].text;
        }
        if (const auto name = element->AccessibleName(); !name.empty())
            return name;
        if (auto* parent = dynamic_cast<SettingsCard*>(element->Parent()))
            return parent->AccessibleName();
        if (Count())
            return AutomationNode(*element, Selected()).Name(storage);
        if (As<ToggleSwitch>())
            return (As<CheckBox>() ? labels::kCheckBox : labels::kToggleSwitch).Resolve(storage);
        if (As<ComboBox>())
            return labels::kComboBox.Resolve(storage);
        if (As<RadioButtons>())
            return labels::kRadioButtons.Resolve(storage);
        return {};
    }
    CONTROLTYPEID Type() const noexcept
    {
        if (item != kSelf)
            return As<ComboBox>() || As<NavigationView>() ? UIA_ListItemControlTypeId : UIA_RadioButtonControlTypeId;
        if (IsRoot() && Window())
            return UIA_WindowControlTypeId;
        if (As<HyperlinkButton>())
            return UIA_HyperlinkControlTypeId;
        if (As<Button>() || As<ColorPicker>() || As<SettingsExpander>())
            return UIA_ButtonControlTypeId;
        if (As<ToggleSwitch>())
            return UIA_CheckBoxControlTypeId;
        if (As<ComboBox>())
            return UIA_ComboBoxControlTypeId;
        if (As<NavigationView>())
            return UIA_ListControlTypeId;
        if (As<Slider>())
            return UIA_SliderControlTypeId;
        if (As<NumberBox>())
            return UIA_SpinnerControlTypeId;
        if (As<HexInput>())
            return UIA_EditControlTypeId;
        if (As<EffectPreview>())
            return UIA_ImageControlTypeId;
        if (As<TextBlock>() || As<InfoBar>())
            return UIA_TextControlTypeId;
        if (As<RadioButtons>() || As<SettingsCard>() || element->IsOverlay())
            return UIA_GroupControlTypeId;
        return UIA_PaneControlTypeId;
    }

    UiaRect Bounds() const noexcept
    {
        auto rect = element->Bounds();
        if (item != kSelf)
        {
            if (auto* combo = As<ComboBox>())
            {
                const auto r = combo->ItemScreenBounds(item);
                return {double(r.left), double(r.top), double(r.right - r.left), double(r.bottom - r.top)};
            }
            rect = As<RadioButtons>()->Row(item);
        }
        POINT point{};
        double scale = 1;
        if (const auto hwnd = Window())
        {
            ::ClientToScreen(hwnd, &point);
            scale = Dpi{::GetDpiForWindow(hwnd)}.Scale();
        }
        return {point.x + rect.x * scale, point.y + rect.y * scale, rect.width * scale, rect.height * scale};
    }

    bool Offscreen() const
    {
        if (Window() && (!::IsWindowVisible(Window()) || ::IsIconic(Window())))
            return true;
        const auto bounds = Bounds();
        if (bounds.width <= 0 || bounds.height <= 0)
            return true;
        if (item != kSelf && As<ComboBox>())
            return false;
        for (auto* p = element; !p->IsOverlay() && p->Parent(); p = p->Parent())
        {
            const auto clip = AutomationNode(*p->Parent()).Bounds();
            if (clip.left + clip.width <= bounds.left || clip.top + clip.height <= bounds.top ||
                bounds.left + bounds.width <= clip.left || bounds.top + bounds.height <= clip.top)
                return true;
        }
        return false;
    }

    HRESULT Create(Simple** out) const noexcept;
    template <class T> HRESULT Query(T** out) const noexcept
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        Microsoft::WRL::ComPtr<Simple> simple;
        RETURN_IF_FAILED(Create(simple.GetAddressOf()));
        return simple.CopyTo(out);
    }
};

namespace
{
template <class Interface> class Pattern : public ComObject<Interface>
{
  public:
    explicit Pattern(AutomationNode node) noexcept : m_node(node) {}

  protected:
    AutomationNode m_node;
};

class InvokePattern final : public Pattern<IInvokeProvider>
{
  public:
    using Pattern::Pattern;
    HRESULT STDMETHODCALLTYPE Invoke() noexcept override
    try
    {
        RETURN_IF_FAILED(m_node.Ready(true));
        m_node.Invoke();
        return S_OK;
    }
    CATCH_RETURN()
};

class TogglePattern final : public Pattern<IToggleProvider>
{
  public:
    using Pattern::Pattern;
    HRESULT STDMETHODCALLTYPE Toggle() noexcept override
    try
    {
        RETURN_IF_FAILED(m_node.Ready(true));
        m_node.Invoke();
        return S_OK;
    }
    CATCH_RETURN()
    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState* out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        return Write(out, m_node.As<ToggleSwitch>()->Checked() ? ToggleState_On : ToggleState_Off);
    }
};

class RangePattern final : public Pattern<IRangeValueProvider>
{
  public:
    using Pattern::Pattern;
    HRESULT STDMETHODCALLTYPE SetValue(double requested) noexcept override
    try
    {
        RETURN_IF_FAILED(m_node.Ready(true));
        auto& range = *m_node.As<RangeControl>();
        if (requested < range.Minimum() || requested > range.Maximum())
            return E_INVALIDARG;
        RETURN_IF_FAILED(range.SetValue(requested));
        return S_OK;
    }
    CATCH_RETURN()
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        return Write<BOOL>(out, !m_node.element->Enabled());
    }
    HRESULT STDMETHODCALLTYPE get_Minimum(double* out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        return Write(out, m_node.As<RangeControl>()->Minimum());
    }
    HRESULT STDMETHODCALLTYPE get_Maximum(double* out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        return Write(out, m_node.As<RangeControl>()->Maximum());
    }
    HRESULT STDMETHODCALLTYPE get_SmallChange(double* out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        return Write(out, m_node.As<RangeControl>()->Step());
    }
    HRESULT STDMETHODCALLTYPE get_LargeChange(double* out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        const auto& range = *m_node.As<RangeControl>();
        return Write(out, std::min(range.Maximum() - range.Minimum(), 10 * range.Step()));
    }
    HRESULT STDMETHODCALLTYPE get_Value(double* out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        return Write(out, m_node.As<RangeControl>()->Value());
    }
};

class ValuePattern final : public Pattern<IValueProvider>
{
  public:
    using Pattern::Pattern;
    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR text) noexcept override
    try
    {
        RETURN_IF_FAILED(m_node.Ready(true));
        return text ? m_node.As<HexInput>()->SetText(text) : E_INVALIDARG;
    }
    CATCH_RETURN()
    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        return Write<BOOL>(out, !m_node.element->Enabled());
    }
    HRESULT STDMETHODCALLTYPE get_Value(BSTR* out) noexcept override
    try
    {
        RETURN_IF_FAILED(m_node.Ready());
        return String(m_node.As<HexInput>()->Text(), out);
    }
    CATCH_RETURN()
};

class SelectionPattern final : public Pattern<ISelectionProvider>
{
  public:
    using Pattern::Pattern;
    HRESULT STDMETHODCALLTYPE get_CanSelectMultiple(BOOL* out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        return Write(out, FALSE);
    }
    HRESULT STDMETHODCALLTYPE get_IsSelectionRequired(BOOL* out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        return Write<BOOL>(out, m_node.Count() != 0);
    }
    HRESULT STDMETHODCALLTYPE GetSelection(SAFEARRAY** out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        if (!m_node.Count())
            return Array(VT_UNKNOWN, nullptr, 0, out);
        auto selected = m_node;
        selected.item = m_node.Selected();
        Microsoft::WRL::ComPtr<Simple> provider;
        RETURN_IF_FAILED(selected.Create(provider.GetAddressOf()));
        return Array(VT_UNKNOWN, provider.Get(), 1, out);
    }
};

class ItemPattern final : public Pattern<ISelectionItemProvider>
{
  public:
    using Pattern::Pattern;
    HRESULT STDMETHODCALLTYPE Select() noexcept override
    try
    {
        RETURN_IF_FAILED(m_node.Ready(true));
        RETURN_IF_FAILED(m_node.Select());
        return S_OK;
    }
    CATCH_RETURN()
    HRESULT STDMETHODCALLTYPE AddToSelection() noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready(true));
        return m_node.Selected() == m_node.item ? S_OK : UIA_E_INVALIDOPERATION;
    }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready(true));
        return m_node.Selected() == m_node.item ? UIA_E_INVALIDOPERATION : S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL* out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        return Write<BOOL>(out, m_node.Selected() == m_node.item);
    }
    HRESULT STDMETHODCALLTYPE get_SelectionContainer(Simple** out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        return m_node.element->GetAutomationProvider(out);
    }
};

template <class T> HRESULT Provide(const AutomationNode& node, IUnknown** out) noexcept
{
    auto pattern = Make<T>(node);
    if (!pattern)
        return E_OUTOFMEMORY;
    return pattern.CopyTo(out);
}

template <class... Extra> class Provider : public ComObject<Simple, Fragment, Extra...>
{
  public:
    explicit Provider(AutomationNode node) noexcept : m_node(node) {}
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* out) noexcept override
    {
        return Write(
            out, static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading));
    }
    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(Simple** out) noexcept override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        RETURN_IF_FAILED(m_node.Ready());
        if (m_node.IsRoot() && m_node.Window())
            return ::UiaHostProviderFromHwnd(m_node.Window(), out);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID id, IUnknown** out) noexcept override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        RETURN_IF_FAILED(m_node.Ready());
        if (m_node.item != kSelf)
            return id == UIA_SelectionItemPatternId ? Provide<ItemPattern>(m_node, out) : S_OK;
        if (id == UIA_InvokePatternId &&
            (m_node.As<Button>() || m_node.As<SettingsExpander>() || m_node.As<ColorPicker>()))
            return Provide<InvokePattern>(m_node, out);
        if (id == UIA_TogglePatternId && m_node.As<ToggleSwitch>())
            return Provide<TogglePattern>(m_node, out);
        if (id == UIA_RangeValuePatternId && m_node.As<RangeControl>())
            return Provide<RangePattern>(m_node, out);
        if (id == UIA_ValuePatternId && m_node.As<HexInput>())
            return Provide<ValuePattern>(m_node, out);
        if (id == UIA_SelectionPatternId && (m_node.As<RadioButtons>() || m_node.As<ComboBox>()))
            return Provide<SelectionPattern>(m_node, out);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID id, VARIANT* out) noexcept override
    try
    {
        if (!out)
            return E_POINTER;
        ::VariantInit(out);
        RETURN_IF_FAILED(m_node.Ready());
        const auto boolean = [&](bool flag) {
            out->vt = VT_BOOL;
            out->boolVal = flag ? VARIANT_TRUE : VARIANT_FALSE;
        };
        auto& view = *m_node.element;
        switch (id)
        {
        case UIA_NamePropertyId: {
            std::wstring storage;
            out->vt = VT_BSTR;
            return String(m_node.Name(storage), &out->bstrVal);
        }
        case UIA_ControlTypePropertyId:
            out->vt = VT_I4;
            out->lVal = m_node.Type();
            break;
        case UIA_BoundingRectanglePropertyId: {
            const auto rect = m_node.Bounds();
            double values[]{rect.left, rect.top, rect.width, rect.height};
            RETURN_IF_FAILED(Array(VT_R8, values, 4, &out->parray));
            out->vt = VT_ARRAY | VT_R8;
            break;
        }
        case UIA_IsKeyboardFocusablePropertyId:
            boolean(view.Focusable() && view.Enabled());
            break;
        case UIA_HasKeyboardFocusPropertyId:
            boolean(view.Focused() == &view && (m_node.item == kSelf || m_node.item == m_node.Selected()));
            break;
        case UIA_IsEnabledPropertyId:
            boolean(view.Enabled());
            break;
        case UIA_IsOffscreenPropertyId:
            boolean(m_node.Offscreen());
            break;
        case UIA_IsControlElementPropertyId:
        case UIA_IsContentElementPropertyId:
            boolean(m_node.Type() != UIA_PaneControlTypeId);
            break;
        }
        return S_OK;
    }
    CATCH_RETURN()

    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction, Fragment** out) noexcept override
    try
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        RETURN_IF_FAILED(m_node.Ready());
        auto& view = *m_node.element;
        auto* parent = view.Parent();
        const auto count = m_node.Count();
        const bool first = direction == NavigateDirection_FirstChild;
        const bool last = direction == NavigateDirection_LastChild;
        const bool next = direction == NavigateDirection_NextSibling;
        const bool previous = direction == NavigateDirection_PreviousSibling;
        if (direction == NavigateDirection_Parent)
        {
            if (m_node.item != kSelf)
                return AutomationNode(view).Query(out);
            return parent ? AutomationNode(*parent).Query(out) : S_OK;
        }
        if (m_node.item != kSelf)
        {
            const size_t index = m_node.item;
            if (next && index + 1 < count)
                return AutomationNode(view, index + 1).Query(out);
            if (previous && index > 0)
                return AutomationNode(view, index - 1).Query(out);
            return S_OK;
        }
        if ((first || last) && count)
            return AutomationNode(view, first ? 0 : count - 1).Query(out);
        if (!first && !last && !next && !previous)
            return E_INVALIDARG;
        if ((next || previous) && !parent)
            return S_OK;
        const auto children = (first || last ? view : *parent).Children();
        bool accept = first || last;
        for (size_t i = 0; i < children.size(); ++i)
        {
            auto& child = *children[last || previous ? children.size() - 1 - i : i];
            if (accept && child.Visible())
                return AutomationNode(child).Query(out);
            if (&child == &view)
                accept = true;
        }
        return S_OK;
    }
    CATCH_RETURN()

    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** out) noexcept override
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        RETURN_IF_FAILED(m_node.Ready());
        if (m_node.IsRoot() && m_node.Window())
            return S_OK;
        int parts[]{UiaAppendRuntimeId, *m_node.token.lock(),
                    m_node.item == kSelf ? 0 : static_cast<int>(m_node.item + 1)};
        return Array(VT_I4, parts, 3, out);
    }
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* out) noexcept override
    {
        RETURN_IF_FAILED(m_node.Ready());
        return Write(out, m_node.Bounds());
    }
    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** out) noexcept override
    {
        return Write<SAFEARRAY*>(out, nullptr);
    }
    HRESULT STDMETHODCALLTYPE SetFocus() noexcept override
    try
    {
        RETURN_IF_FAILED(m_node.Ready(true));
        if (m_node.Window())
            ::SetFocus(m_node.Window());
        if (m_node.item != kSelf)
            RETURN_IF_FAILED(m_node.Select());
        RETURN_IF_FAILED(m_node.Ready(true));
        return m_node.element->Focus(true) ? S_OK : UIA_E_INVALIDOPERATION;
    }
    CATCH_RETURN()
    HRESULT STDMETHODCALLTYPE get_FragmentRoot(Root** out) noexcept override
    try
    {
        RETURN_IF_FAILED(m_node.Ready());
        auto* root = m_node.element;
        while (root->Parent())
            root = root->Parent();
        return AutomationNode(*root).Query(out);
    }
    CATCH_RETURN()
  protected:
    AutomationNode m_node;
};

class WindowProvider final : public Provider<Root>
{
  public:
    using Provider::Provider;
    HRESULT STDMETHODCALLTYPE ElementProviderFromPoint(double x, double y, Fragment** out) noexcept override
    try
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        RETURN_IF_FAILED(m_node.Ready());
        POINT origin{};
        double scale = 1;
        if (const auto window = m_node.Window())
        {
            ::ClientToScreen(window, &origin);
            scale = Dpi{::GetDpiForWindow(window)}.Scale();
        }
        const Point point{static_cast<float>((x - origin.x) / scale), static_cast<float>((y - origin.y) / scale)};
        auto* hit = m_node.element->HitTest(point);
        if (auto* combo = dynamic_cast<ComboBox*>(m_node.element->Focused()); combo && combo->IsOpen())
        {
            AutomationNode node(*combo);
            for (size_t i = 0; i < node.Count(); ++i)
            {
                node.item = i;
                const auto rect = node.Bounds();
                if (x >= rect.left && x < rect.left + rect.width && y >= rect.top && y < rect.top + rect.height)
                    return node.Query(out);
            }
        }
        if (!hit)
            return S_OK;
        AutomationNode node(*hit);
        if (node.As<RadioButtons>())
        {
            const auto row = static_cast<size_t>((point.y - hit->Bounds().y) / metrics::kRow);
            if (row < node.Count())
                node.item = row;
        }
        return node.Query(out);
    }
    CATCH_RETURN()

    HRESULT STDMETHODCALLTYPE GetFocus(Fragment** out) noexcept override
    try
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        RETURN_IF_FAILED(m_node.Ready());
        auto* focus = m_node.element->Focused();
        return focus ? AutomationNode(*focus).Query(out) : S_OK;
    }
    CATCH_RETURN()
};
} // namespace

HRESULT AutomationNode::Create(Simple** out) const noexcept
{
    if (!out)
        return E_POINTER;
    *out = nullptr;
    RETURN_IF_FAILED(Ready());
    Microsoft::WRL::ComPtr<Simple> provider;
    if (IsRoot())
        provider = Make<WindowProvider>(*this);
    else
        provider = Make<Provider<>>(*this);
    if (!provider)
        return E_OUTOFMEMORY;
    *out = provider.Detach();
    return S_OK;
}

HRESULT Element::GetAutomationProvider(Simple** provider) noexcept
try
{
    return AutomationNode(*this).Create(provider);
}
CATCH_RETURN()

LRESULT ReturnAutomationRoot(HWND window, WPARAM wParam, LPARAM lParam, Element& root) noexcept
{
    Microsoft::WRL::ComPtr<Simple> provider;
    if (FAILED(root.GetAutomationProvider(provider.GetAddressOf())))
        return 0;
    return ::UiaReturnRawElementProvider(window, wParam, lParam, provider.Get());
}

void RaiseAutomationFocus(Element& target) noexcept
{
    if (!::UiaClientsAreListening())
        return;
    Microsoft::WRL::ComPtr<Simple> provider;
    if (SUCCEEDED(target.GetAutomationProvider(provider.GetAddressOf())))
        ::UiaRaiseAutomationEvent(provider.Get(), UIA_AutomationFocusChangedEventId);
}
} // namespace gp::ui::framework
