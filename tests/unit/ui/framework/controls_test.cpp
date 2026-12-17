#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/controls/check_box.h>
#include <gp/ui/framework/controls/combo_box.h>
#include <gp/ui/framework/controls/navigation_view.h>
#include <gp/ui/framework/controls/settings_expander.h>
#include <gp/ui/framework/controls/text_block.h>

#include <gtest/gtest.h>

#include <memory>
#include <utility>

namespace gp::ui::framework
{
namespace
{
void Press(Element& element, unsigned key)
{
    element.OnKey({key, true});
    element.OnKey({key, false});
}

TEST(FrameworkControls, CardDescriptionUpdatesWithoutChangingTitle)
{
    SettingsCard card(L"", L"Title", L"Initial");
    EXPECT_EQ(card.Description(), L"Initial");
    card.SetDescription(L"Updated");
    EXPECT_EQ(card.Description(), L"Updated");
    card.SetDescription(L"Updated");
    EXPECT_EQ(card.Description(), L"Updated");
    card.SetDescription({});
    EXPECT_TRUE(card.Description().empty());
    EXPECT_EQ(card.AccessibleName(), L"Title");
}

TEST(FrameworkControls, ToggleRequiresReleaseInsideAndStopsAnimating)
{
    ToggleSwitch toggle;
    toggle.Arrange({0, 0, 64, 32});
    int count = 0;
    toggle.onChanged = [&](bool) { ++count; };
    EXPECT_TRUE(toggle.OnMouse({MouseAction::Down, {8, 8}}));
    EXPECT_TRUE(toggle.Pressed());
    EXPECT_FALSE(toggle.Checked());
    toggle.OnMouse({MouseAction::Move, {90, 8}});
    EXPECT_FALSE(toggle.Hovered());
    toggle.OnMouse({MouseAction::Up, {90, 8}});
    EXPECT_EQ(count, 0);
    toggle.OnMouse({MouseAction::Down, {8, 8}});
    toggle.OnMouse({MouseAction::Up, {8, 8}});
    EXPECT_TRUE(toggle.Checked());
    EXPECT_EQ(count, 1);
    EXPECT_TRUE(toggle.Advance(0.05f));
    EXPECT_FALSE(toggle.Advance(0.11f));
    toggle.SetEnabled(false);
    EXPECT_FALSE(toggle.OnMouse({MouseAction::Down, {8, 8}}));
    Press(toggle, VK_SPACE);
    EXPECT_EQ(count, 1);
}

TEST(FrameworkControls, KeyboardRepeatAndLostFocusDoNotDoubleToggle)
{
    ToggleSwitch toggle;
    ASSERT_TRUE(toggle.Focus(true));
    toggle.OnKey({VK_SPACE, true});
    toggle.OnKey({VK_SPACE, true});
    toggle.OnKey({VK_SPACE, false});
    EXPECT_TRUE(toggle.Checked());
    Press(toggle, VK_RETURN);
    EXPECT_FALSE(toggle.Checked());
    toggle.OnKey({VK_SPACE, true});
    toggle.ClearFocus();
    toggle.OnKey({VK_SPACE, false});
    EXPECT_FALSE(toggle.Checked());
    EXPECT_FALSE(toggle.Pressed());
}

TEST(FrameworkControls, AnimationReversesFromCurrentPosition)
{
    Animation slide;
    slide.Start(1);
    EXPECT_TRUE(slide.Advance(0.075f));
    const float midpoint = slide.Value();
    EXPECT_GT(midpoint, 0.5f);
    EXPECT_LT(midpoint, 1);
    slide.Start(0);
    EXPECT_FLOAT_EQ(slide.Value(), midpoint);
    EXPECT_FALSE(slide.Advance(0.15f));
    EXPECT_FLOAT_EQ(slide.Value(), 0);
}

TEST(FrameworkControls, ComboCommitsOnlyOnConfirmationAndClamps)
{
    ComboBox combo({L"one", L"two", L"three"}, 1);
    size_t changes = 0;
    combo.onChanged = [&](size_t) { ++changes; };
    Press(combo, VK_SPACE);
    ASSERT_TRUE(combo.IsOpen());
    Press(combo, VK_DOWN);
    Press(combo, VK_DOWN);
    EXPECT_EQ(combo.Highlighted(), 2U);
    EXPECT_EQ(combo.Selected(), 1U);
    Press(combo, VK_ESCAPE);
    EXPECT_FALSE(combo.IsOpen());
    EXPECT_EQ(combo.Highlighted(), 1U);
    EXPECT_EQ(changes, 0U);
    ASSERT_EQ(combo.Open(), S_OK);
    Press(combo, VK_UP);
    Press(combo, VK_RETURN);
    EXPECT_FALSE(combo.IsOpen());
    EXPECT_EQ(combo.Selected(), 0U);
    Press(combo, VK_UP);
    EXPECT_EQ(changes, 1U);
    Press(combo, VK_DOWN);
    EXPECT_EQ(changes, 2U);
    EXPECT_EQ(combo.Select(9), E_INVALIDARG);
    EXPECT_EQ(combo.Selected(), 1U);
}

TEST(FrameworkControls, ComboCancelsOnBlurAndIgnoresEmptyList)
{
    ComboBox empty({});
    EXPECT_EQ(empty.Open(), S_FALSE);
    EXPECT_FALSE(empty.Focus());
    ComboBox combo({L"A", L"B"});
    ASSERT_TRUE(combo.Focus());
    ASSERT_EQ(combo.Open(), S_OK);
    Press(combo, VK_DOWN);
    combo.ClearFocus();
    EXPECT_FALSE(combo.IsOpen());
    EXPECT_EQ(combo.Selected(), 0U);
}

TEST(FrameworkControls, TabOrderSkipsHiddenAndDisabledBranchesAndWraps)
{
    StackPanel root;
    EXPECT_FALSE(root.MoveFocus());
    ASSERT_EQ(root.AddChild(std::make_unique<Button>(L"first")), S_OK);
    auto group = std::make_unique<SettingsExpander>(L"", L"group");
    auto& expander = *group;
    ASSERT_EQ(expander.AddChild(std::make_unique<CheckBox>()), S_OK);
    ASSERT_EQ(root.AddChild(std::move(group)), S_OK);
    ASSERT_EQ(root.AddChild(std::make_unique<ToggleSwitch>()), S_OK);
    auto* first = root.Children()[0].get();
    auto* last = root.Children()[2].get();
    ASSERT_TRUE(root.MoveFocus(true));
    EXPECT_EQ(root.Focused(), last);
    EXPECT_TRUE(last->KeyboardFocused());
    root.MoveFocus();
    EXPECT_EQ(root.Focused(), first);
    root.MoveFocus();
    EXPECT_EQ(root.Focused(), &expander);
    root.MoveFocus();
    EXPECT_EQ(root.Focused(), last);
    root.MoveFocus(true);
    Press(expander, VK_RETURN);
    EXPECT_TRUE(expander.Expanded());
    root.MoveFocus();
    EXPECT_EQ(root.Focused(), expander.Children()[0].get());
    expander.SetEnabled(false);
    EXPECT_EQ(root.Focused(), nullptr);
    first->SetVisible(false);
    root.MoveFocus();
    EXPECT_EQ(root.Focused(), last);
    last->Focus(false);
    EXPECT_FALSE(last->KeyboardFocused());
}

TEST(FrameworkControls, KeyboardFocusScrollsIntoView)
{
    ScrollViewer viewer;
    auto stack = std::make_unique<StackPanel>();
    ASSERT_EQ(stack->AddChild(std::make_unique<ToggleSwitch>()), S_OK);
    ASSERT_EQ(stack->AddChild(std::make_unique<ToggleSwitch>()), S_OK);
    ASSERT_EQ(viewer.AddChild(std::move(stack)), S_OK);
    viewer.Measure({100, 32});
    viewer.Arrange({0, 0, 100, 32});
    ASSERT_TRUE(viewer.MoveFocus(true));
    EXPECT_FLOAT_EQ(viewer.Offset(), 32);
}

TEST(FrameworkControls, GroupArrowsAndPointerSelection)
{
    NavigationView nav({{L"one", L""}, {L"two", L""}, {L"three", L""}});
    nav.Arrange({0, 0, 180, 108});
    Press(nav, VK_UP);
    EXPECT_EQ(nav.Selected(), 2U);
    EXPECT_TRUE(nav.Advance(0.08f));
    EXPECT_FALSE(nav.Advance(0.08f));
    nav.OnMouse({MouseAction::Down, {8, 50}});
    nav.OnMouse({MouseAction::Up, {8, 50}});
    EXPECT_EQ(nav.Selected(), 1U);
    EXPECT_EQ(nav.Select(3), E_INVALIDARG);
}

TEST(FrameworkControls, TextWrapGrowsHeightAndSingleLineStaysBounded)
{
    const auto text = L"Long text that must wrap across several lines.";
    TextBlock wrapped(text);
    TextBlock single(text, TextLevel::Body, false, true);
    const auto lines = wrapped.Measure({80, 500});
    const auto line = single.Measure({80, 500});
    EXPECT_LE(line.width, 80);
    EXPECT_GT(lines.height, line.height);
}
} // namespace
} // namespace gp::ui::framework
