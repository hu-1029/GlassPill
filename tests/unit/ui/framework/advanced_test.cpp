#include <gp/ui/framework/controls/color_picker.h>
#include <gp/ui/framework/controls/number_box.h>
#include <gp/ui/framework/controls/slider.h>

#include <gtest/gtest.h>

#include <limits>

namespace gp::ui::framework
{
namespace
{
TEST(ColorModel, RoundTripsEveryHueSectorIncludingGrayAndAlpha)
{
    for (auto argb :
         {0U, 0xFFFFFFFFU, 0x00808080U, 0xFF0000FFU, 0x7F722E19U, 0x10734499U, 0xFFD3F320U, 0x21449777U, 0x00FF0034U})
    {
        const auto color = base::config::ColorFromArgb(argb);
        EXPECT_EQ(HsvToRgb(RgbToHsv(color)), color);
        const auto parsed = ParseHex(FormatHex(color));
        ASSERT_TRUE(parsed.Ok());
        EXPECT_EQ(parsed.Value(), color);
    }
    EXPECT_EQ(HsvToRgb({-120, 1, 1, 90}), (Color{0, 0, 255, 90}));
    EXPECT_EQ(HsvToRgb({360, 2, 2}), (Color{255, 0, 0, 255}));
    EXPECT_DOUBLE_EQ(RgbToHsv({0, 255, 0}).hue, 120);
    EXPECT_DOUBLE_EQ(RgbToHsv({0, 0, 0}).saturation, 0);
}

TEST(ColorModel, RequiresExactlyEightArgbDigits)
{
    auto parsed = ParseHex(L"#01abcD0f");
    ASSERT_TRUE(parsed.Ok());
    EXPECT_EQ(parsed.Value(), (Color{171, 205, 15, 1}));
    EXPECT_EQ(FormatHex(parsed.Value()), L"#01ABCD0F");
    for (auto bad : {L"", L"#ABCDEF", L"#112233445", L"00112233", L"#0000000G", L"#00-00000", L" 00112233"})
        EXPECT_EQ(ParseHex(bad).Error(), E_INVALIDARG);
}

TEST(AdvancedControls, SliderSnapsFromMinimumAndIncludesPartialEndStep)
{
    Slider slider(-3, 10, 4, -99);
    EXPECT_DOUBLE_EQ(slider.Value(), -3);
    int changes = 0;
    slider.onChanged = [&](double) { ++changes; };
    EXPECT_EQ(slider.SetValue(-1), S_OK);
    EXPECT_EQ(slider.SetValue(2), S_FALSE);
    EXPECT_DOUBLE_EQ(slider.Value(), 1);
    EXPECT_EQ(slider.SetValue(98), S_OK);
    EXPECT_DOUBLE_EQ(slider.Value(), 10);
    slider.OnKey({VK_LEFT, true});
    EXPECT_DOUBLE_EQ(slider.Value(), 9);
    slider.OnKey({VK_UP, true});
    EXPECT_DOUBLE_EQ(slider.Value(), 10);
    EXPECT_EQ(slider.SetRange(1, 0, 1), E_INVALIDARG);
    EXPECT_EQ(slider.SetRange(0, 10, 0), E_INVALIDARG);
    EXPECT_EQ(slider.SetValue(std::numeric_limits<double>::quiet_NaN()), E_INVALIDARG);
    EXPECT_EQ(changes, 4);
    EXPECT_EQ(slider.SetRange(2, 2, 1), S_OK);
    EXPECT_DOUBLE_EQ(slider.Value(), 2);
}

TEST(AdvancedControls, SliderCapturesDragBeyondBoundsAndReportsFinalValue)
{
    Slider slider(0, 1, 0.25);
    slider.Arrange({0, 0, 280, 60});
    double finalValue = -1;
    slider.onDragCompleted = [&](double value) { finalValue = value; };
    ASSERT_TRUE(slider.OnMouse({MouseAction::Down, {112, 40}}));
    EXPECT_TRUE(slider.Dragging());
    EXPECT_DOUBLE_EQ(slider.Value(), 0.5);
    slider.OnMouse({MouseAction::Move, {-30, 40}});
    EXPECT_DOUBLE_EQ(slider.Value(), 0);
    slider.OnMouse({MouseAction::Up, {320, 10}});
    EXPECT_FALSE(slider.Dragging());
    EXPECT_DOUBLE_EQ(finalValue, 1);
}

TEST(AdvancedControls, NumberBoxValidatesInputAndStepsBothWays)
{
    NumberBox number(-5, 5, 0.5);
    EXPECT_EQ(number.Commit(L"-1.5"), S_OK);
    for (auto bad : {L"", L"2x", L"6", L"-6", L"nan", L"inf"})
        EXPECT_EQ(number.Commit(bad), E_INVALIDARG);
    EXPECT_DOUBLE_EQ(number.Value(), -1.5);
    number.Arrange({0, 0, 120, 36});
    for (auto y : {8.f, 28.f})
    {
        number.OnMouse({MouseAction::Down, {110, y}});
        number.OnMouse({MouseAction::Up, {110, y}});
        EXPECT_DOUBLE_EQ(number.Value(), y == 8 ? -1 : -1.5);
    }
    number.OnChar(L'4');
    number.OnKey({VK_RETURN, true});
    EXPECT_DOUBLE_EQ(number.Value(), 4);
}

TEST(AdvancedControls, PopupEscapesParentClipAndTracksDistinctRecentColors)
{
    StackPanel root;
    auto picker = std::make_unique<ColorPicker>();
    auto& view = *picker;
    ASSERT_EQ(root.AddChild(std::move(picker)), S_OK);
    root.Measure({500, 500});
    root.Arrange({0, 0, 500, 500});
    for (auto value : {1U, 2U, 1U})
    {
        view.Open();
        ASSERT_NE(root.Overlay(), nullptr);
        ASSERT_NE(dynamic_cast<HexInput*>(root.Focused()), nullptr);
        EXPECT_EQ(root.HitTest({20, 60}), root.Overlay()->Children()[0].get());
        for (auto ch : FormatHex(base::config::ColorFromArgb(value)))
            root.Focused()->OnChar(ch);
        EXPECT_EQ(base::config::ColorToArgb(view.Value()), value);
        view.Close();
        EXPECT_EQ(root.Overlay(), nullptr);
    }
    ASSERT_EQ(view.Recent().size(), 2U);
    EXPECT_EQ(base::config::ColorToArgb(view.Recent()[0]), 1U);
    EXPECT_EQ(base::config::ColorToArgb(view.Recent()[1]), 2U);
}
} // namespace
} // namespace gp::ui::framework
