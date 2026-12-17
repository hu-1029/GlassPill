#include <gp/base/core/scope.h>
#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/controls/check_box.h>
#include <gp/ui/framework/controls/color_picker.h>
#include <gp/ui/framework/controls/combo_box.h>
#include <gp/ui/framework/controls/number_box.h>
#include <gp/ui/framework/controls/radio_buttons.h>
#include <gp/ui/framework/controls/slider.h>
#include <gp/ui/framework/i18n.h>

#include <gtest/gtest.h>

#include <Objbase.h>
#include <UIAutomation.h>
#include <vector>
#include <wrl/client.h>

namespace gp::ui::framework
{
namespace
{
using Microsoft::WRL::ComPtr;
using Simple = IRawElementProviderSimple;
using Fragment = IRawElementProviderFragment;

ComPtr<Simple> ProviderOf(Element& view)
{
    ComPtr<Simple> provider;
    EXPECT_EQ(view.GetAutomationProvider(provider.GetAddressOf()), S_OK);
    return provider;
}

template <class T> ComPtr<T> PatternOf(Simple* provider, PATTERNID id)
{
    ComPtr<IUnknown> unknown;
    ComPtr<T> pattern;
    if (provider && provider->GetPatternProvider(id, unknown.GetAddressOf()) == S_OK && unknown)
        EXPECT_EQ(unknown.As(&pattern), S_OK);
    return pattern;
}

TEST(Automation, DirectPropertiesFocusHitTestAndFragmentLifetime)
{
    Element root;
    ASSERT_EQ(root.AddChild(std::make_unique<Button>(L"应用")), S_OK);
    root.Arrange({10, 20, 140, 36});
    auto& button = *root.Children()[0];
    auto provider = ProviderOf(button);
    ASSERT_NE(provider.Get(), nullptr);
    VARIANT value{};
    ASSERT_EQ(provider->GetPropertyValue(UIA_NamePropertyId, &value), S_OK);
    ASSERT_EQ(value.vt, VT_BSTR);
    EXPECT_STREQ(value.bstrVal, L"应用");
    ::VariantClear(&value);
    ASSERT_EQ(provider->GetPropertyValue(UIA_ControlTypePropertyId, &value), S_OK);
    EXPECT_EQ(value.lVal, UIA_ButtonControlTypeId);
    ASSERT_EQ(provider->GetPropertyValue(UIA_IsKeyboardFocusablePropertyId, &value), S_OK);
    EXPECT_EQ(value.boolVal, VARIANT_TRUE);
    ASSERT_EQ(provider->GetPropertyValue(UIA_HasKeyboardFocusPropertyId, &value), S_OK);
    EXPECT_EQ(value.boolVal, VARIANT_FALSE);
    ASSERT_EQ(provider->GetPropertyValue(UIA_BoundingRectanglePropertyId, &value), S_OK);
    ASSERT_EQ(value.vt, VT_ARRAY | VT_R8);
    LONG index = 2;
    double width{};
    EXPECT_EQ(::SafeArrayGetElement(value.parray, &index, &width), S_OK);
    EXPECT_DOUBLE_EQ(width, 140);
    ::VariantClear(&value);
    ComPtr<IRawElementProviderFragmentRoot> tree;
    ASSERT_EQ(ProviderOf(root).As(&tree), S_OK);
    ComPtr<Fragment> hit;
    ASSERT_EQ(tree->ElementProviderFromPoint(15, 30, &hit), S_OK);
    ASSERT_NE(hit.Get(), nullptr);
    ASSERT_EQ(hit->SetFocus(), S_OK);
    ASSERT_EQ(provider->GetPropertyValue(UIA_HasKeyboardFocusPropertyId, &value), S_OK);
    EXPECT_EQ(value.boolVal, VARIANT_TRUE);
    ComPtr<Fragment> focused;
    ASSERT_EQ(tree->GetFocus(&focused), S_OK);
    ASSERT_NE(focused.Get(), nullptr);
    UiaRect rect{};
    ASSERT_EQ(focused->get_BoundingRectangle(&rect), S_OK);
    EXPECT_DOUBLE_EQ(rect.top, 20);
    bool invoked = false;
    static_cast<Button&>(button).onClick = [&] { invoked = true; };
    auto action = PatternOf<IInvokeProvider>(provider.Get(), UIA_InvokePatternId);
    ASSERT_NE(action.Get(), nullptr);
    EXPECT_EQ(action->Invoke(), S_OK);
    EXPECT_TRUE(invoked);
    button.SetEnabled(false);
    EXPECT_EQ(action->Invoke(), UIA_E_ELEMENTNOTENABLED);
    root.ClearChildren();
    EXPECT_EQ(action->Invoke(), UIA_E_ELEMENTNOTAVAILABLE);
    EXPECT_EQ(provider->GetPropertyValue(UIA_NamePropertyId, &value), UIA_E_ELEMENTNOTAVAILABLE);
}

TEST(Automation, UnnamedControlsFollowLanguageWithoutExposingResourceKeys)
{
    auto& global = I18n::Global();
    global.Reset();
    GP_SCOPE_EXIT
    {
        global.Reset();
    };
    ToggleSwitch toggle;
    CheckBox check(L"");
    ComboBox combo(std::vector<std::wstring>{});
    RadioButtons radio(std::vector<Choice>{});
    const auto expectName = [](Element& element, const wchar_t* expected) {
        auto provider = ProviderOf(element);
        ASSERT_NE(provider.Get(), nullptr);
        VARIANT value{};
        ASSERT_EQ(provider->GetPropertyValue(UIA_NamePropertyId, &value), S_OK);
        ASSERT_EQ(value.vt, VT_BSTR);
        EXPECT_STREQ(value.bstrVal, expected);
        ::VariantClear(&value);
    };
    expectName(toggle, L"开关");
    expectName(check, L"复选框");
    expectName(combo, L"下拉列表");
    expectName(radio, L"选项");
    ASSERT_EQ(global.LoadFromResources(nullptr, LanguagePreference::EnUS), S_OK);
    expectName(toggle, L"Switch");
    expectName(check, L"Check box");
    expectName(combo, L"Combo box");
    expectName(radio, L"Options");
}

TEST(Automation, ToggleRangeAndHexCallTheSameControls)
{
    CheckBox box(L"开启");
    auto toggle = PatternOf<IToggleProvider>(ProviderOf(box).Get(), UIA_TogglePatternId);
    ASSERT_NE(toggle.Get(), nullptr);
    ASSERT_EQ(toggle->Toggle(), S_OK);
    EXPECT_TRUE(box.Checked());
    Slider slider(1, 11, 2);
    NumberBox number(1, 11, 2);
    for (RangeControl* control : std::array<RangeControl*, 2>{&slider, &number})
    {
        auto range = PatternOf<IRangeValueProvider>(ProviderOf(*control).Get(), UIA_RangeValuePatternId);
        ASSERT_NE(range.Get(), nullptr);
        EXPECT_EQ(range->SetValue(12), E_INVALIDARG);
        EXPECT_EQ(range->SetValue(6), S_OK);
        double value{};
        EXPECT_EQ(range->get_Value(&value), S_OK);
        EXPECT_DOUBLE_EQ(value, 7);
        EXPECT_DOUBLE_EQ(control->Value(), 7);
    }
    ColorPicker picker;
    picker.Open();
    ASSERT_NE(picker.Focused(), nullptr);
    auto input = PatternOf<IValueProvider>(ProviderOf(*picker.Focused()).Get(), UIA_ValuePatternId);
    ASSERT_NE(input.Get(), nullptr);
    EXPECT_EQ(input->SetValue(L"#invalid"), E_INVALIDARG);
    ASSERT_EQ(input->SetValue(L"#34ff0000"), S_OK);
    EXPECT_EQ(picker.Value(), (Color{255, 0, 0, 52}));
    BSTR hex{};
    ASSERT_EQ(input->get_Value(&hex), S_OK);
    EXPECT_STREQ(hex, L"#34FF0000");
    ::SysFreeString(hex);
    picker.Close();
    EXPECT_EQ(input->SetValue(L"#FFFFFFFF"), UIA_E_ELEMENTNOTAVAILABLE);
}

TEST(Automation, SelectionExposesVirtualItemsAndContainer)
{
    RadioButtons radio({{L"甲", {}}, {L"乙", {}}});
    ComboBox combo({L"甲", L"乙"});
    for (Element* group : std::array<Element*, 2>{&radio, &combo})
    {
        auto provider = ProviderOf(*group);
        auto selection = PatternOf<ISelectionProvider>(provider.Get(), UIA_SelectionPatternId);
        ASSERT_NE(selection.Get(), nullptr);
        ComPtr<Fragment> parent, child;
        ASSERT_EQ(provider.As(&parent), S_OK);
        ASSERT_EQ(parent->Navigate(NavigateDirection_LastChild, &child), S_OK);
        ASSERT_NE(child.Get(), nullptr);
        ComPtr<Simple> row;
        ASSERT_EQ(child.As(&row), S_OK);
        auto item = PatternOf<ISelectionItemProvider>(row.Get(), UIA_SelectionItemPatternId);
        ASSERT_NE(item.Get(), nullptr);
        ASSERT_EQ(item->Select(), S_OK);
        BOOL selected{};
        EXPECT_EQ(item->get_IsSelected(&selected), S_OK);
        EXPECT_TRUE(selected);
        ComPtr<Simple> container;
        EXPECT_EQ(item->get_SelectionContainer(&container), S_OK);
        EXPECT_NE(container.Get(), nullptr);
        SAFEARRAY* result{};
        ASSERT_EQ(selection->GetSelection(&result), S_OK);
        ASSERT_NE(result, nullptr);
        LONG index = 0;
        ComPtr<IUnknown> entry;
        EXPECT_EQ(::SafeArrayGetElement(result, &index, entry.GetAddressOf()), S_OK);
        ::SafeArrayDestroy(result);
        ASSERT_NE(entry.Get(), nullptr);
        ComPtr<Simple> selectedRow;
        ASSERT_EQ(entry.As(&selectedRow), S_OK);
        VARIANT name{};
        ASSERT_EQ(selectedRow->GetPropertyValue(UIA_NamePropertyId, &name), S_OK);
        EXPECT_STREQ(name.bstrVal, L"乙");
        ::VariantClear(&name);
    }
    EXPECT_EQ(radio.Selected(), 1U);
    EXPECT_EQ(combo.Selected(), 1U);
}
} // namespace
} // namespace gp::ui::framework
