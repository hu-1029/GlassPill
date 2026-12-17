#include <gp/ui/framework/dpi.h>
#include <gp/ui/framework/element.h>

#include <gtest/gtest.h>

#include <cmath>
#include <memory>

namespace gp::ui::framework
{
namespace
{
class Box final : public Element
{
  public:
    Box(int width, int height) : m_size{static_cast<float>(width), static_cast<float>(height)} {}
    Size m_available{};

  private:
    Size OnMeasure(Size available) override
    {
        m_available = available;
        return m_size;
    }
    Size m_size;
};

TEST(FrameworkLayout, VerticalStackSkipsHiddenChildrenAndGaps)
{
    StackPanel stack(Orientation::Vertical, 4);
    ASSERT_EQ(stack.AddChild(std::make_unique<Box>(20, 10)), S_OK);
    ASSERT_EQ(stack.AddChild(std::make_unique<Box>(200, 100)), S_OK);
    ASSERT_EQ(stack.AddChild(std::make_unique<Box>(30, 16)), S_OK);
    const auto children = stack.Children();
    children[1]->SetVisible(false);
    EXPECT_EQ(stack.Measure({80, 60}), (Size{30, 30}));
    stack.Arrange({8, 12, 80, 60});
    EXPECT_EQ(children[0]->Bounds(), (Rect{8, 12, 80, 10}));
    EXPECT_EQ(children[1]->Bounds(), Rect{});
    EXPECT_EQ(children[2]->Bounds(), (Rect{8, 26, 80, 16}));
    EXPECT_EQ(stack.HitTest({8, 22}), &stack);
    EXPECT_EQ(stack.HitTest({8, 26}), children[2].get());
}

TEST(FrameworkLayout, HorizontalStackMeasuresAlongUnboundedAxis)
{
    StackPanel stack(Orientation::Horizontal, 8);
    ASSERT_EQ(stack.AddChild(std::make_unique<Box>(20, 10)), S_OK);
    ASSERT_EQ(stack.AddChild(std::make_unique<Box>(30, 24)), S_OK);
    EXPECT_EQ(stack.Measure({40, 48}), (Size{58, 24}));
    const auto& first = static_cast<Box&>(*stack.Children()[0]);
    EXPECT_TRUE(std::isinf(first.m_available.width));
    EXPECT_FLOAT_EQ(first.m_available.height, 48);
    stack.Arrange({10, 12, 40, 48});
    EXPECT_EQ(stack.Children()[1]->Bounds(), (Rect{38, 12, 30, 48}));
    EXPECT_EQ(stack.HitTest({50, 15}), nullptr);
}

TEST(FrameworkLayout, GridMeasuresLargestCellAndWrapsPartialRow)
{
    Grid grid(2);
    EXPECT_EQ(grid.Measure({100, 60}), Size{});
    ASSERT_EQ(grid.AddChild(std::make_unique<Box>(32, 10)), S_OK);
    ASSERT_EQ(grid.AddChild(std::make_unique<Box>(12, 24)), S_OK);
    ASSERT_EQ(grid.AddChild(std::make_unique<Box>(20, 16)), S_OK);
    EXPECT_EQ(grid.Measure({100, 60}), (Size{64, 48}));
    EXPECT_EQ(static_cast<Box&>(*grid.Children()[0]).m_available, (Size{50, 30}));
    grid.Arrange({8, 12, 101, 60});
    EXPECT_EQ(grid.Children()[1]->Bounds(), (Rect{58.5f, 12, 50.5f, 30}));
    EXPECT_EQ(grid.Children()[2]->Bounds(), (Rect{8, 42, 50.5f, 30}));
    grid.Children()[0]->SetVisible(false);
    EXPECT_EQ(grid.Measure({100, 60}), (Size{40, 24}));
    grid.Arrange({0, 0, 100, 60});
    EXPECT_EQ(grid.Children()[2]->Bounds(), (Rect{50, 0, 50, 60}));
}

TEST(FrameworkLayout, ScrollPreservesPrecisionClampsAndStops)
{
    ScrollViewer viewer;
    ASSERT_EQ(viewer.AddChild(std::make_unique<Box>(80, 300)), S_OK);
    EXPECT_EQ(viewer.AddChild(std::make_unique<Box>(20, 20)), E_INVALIDARG);
    EXPECT_EQ(viewer.Measure({80, 100}), (Size{80, 100}));
    const Rect viewport{0, 4, 80, 100};
    viewer.Arrange(viewport);
    EXPECT_FALSE(viewer.OnMouse({MouseAction::Wheel, {}, -12}));
    ASSERT_TRUE(viewer.OnMouse({MouseAction::Wheel, {}, 0.5f}));
    EXPECT_TRUE(viewer.Advance(0.016f));
    EXPECT_GT(viewer.Offset(), 0);
    EXPECT_LT(viewer.Offset(), 0.5f);
    ASSERT_TRUE(viewer.OnMouse({MouseAction::Wheel, {}, 500}));
    EXPECT_FALSE(viewer.Advance(1));
    viewer.Arrange(viewport);
    EXPECT_FLOAT_EQ(viewer.Offset(), 200);
    EXPECT_FLOAT_EQ(viewer.Children()[0]->Bounds().y, -196);
    EXPECT_EQ(viewer.HitTest({1, 3}), nullptr);
    viewer.Arrange({0, 0, 80, 400});
    EXPECT_FLOAT_EQ(viewer.Offset(), 0);
}

TEST(FrameworkInput, FocusIsExclusiveAndClearedOnCollapse)
{
    Element root;
    ASSERT_EQ(root.AddChild(std::make_unique<Element>()), S_OK);
    auto* child = root.Children().front().get();
    EXPECT_FALSE(child->Focus());
    root.SetFocusable(true);
    child->SetFocusable(true);
    ASSERT_TRUE(root.Focus());
    ASSERT_TRUE(child->Focus());
    EXPECT_EQ(root.Focused(), child);
    root.SetVisible(false);
    EXPECT_EQ(root.Focused(), nullptr);
    EXPECT_FALSE(child->Focus());
}

TEST(FrameworkTheme, AccentVariantsAndSurfacesFollowMode)
{
    constexpr Color accent{100, 150, 200, 255};
    const auto light = Theme::Derive(false, accent);
    const auto dark = Theme::Derive(true, accent);
    EXPECT_FALSE(light.dark);
    EXPECT_TRUE(dark.dark);
    EXPECT_EQ(light.accent, accent);
    EXPECT_EQ(dark.accent, accent);
    EXPECT_EQ(light.accentHover, (Color{90, 135, 180, 255}));
    EXPECT_EQ(light.accentPressed, (Color{80, 120, 160, 255}));
    EXPECT_EQ(dark.accentHover, (Color{116, 161, 206, 255}));
    EXPECT_EQ(dark.accentPressed, (Color{131, 171, 211, 255}));
    EXPECT_LT(light.text.r, light.background.r);
    EXPECT_GT(dark.text.r, dark.background.r);
    EXPECT_LT(dark.textSecondary.a, dark.text.a);
    EXPECT_NE(light.cardBackground, dark.cardBackground);
}

TEST(FrameworkDpi, ScalesAndRoundsSignedCoordinates)
{
    EXPECT_EQ(Dpi{}.ToPixels(96), 96);
    EXPECT_EQ(Dpi{120}.ToPixels(10), 13);
    EXPECT_EQ(Dpi{120}.ToPixels(-10), -13);
    EXPECT_FLOAT_EQ(Dpi{144}.ToDip(15), 10);
    EXPECT_FLOAT_EQ(Dpi{192}.ToDip(-11), -5.5f);
    EXPECT_EQ(Dpi{0}.ToPixels(40), 40);
    const Dpi dpi{168};
    EXPECT_EQ(dpi.ToPixels(dpi.ToDip(-133)), -133);
}
} // namespace
} // namespace gp::ui::framework
