#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/controls/navigation_view.h>
#include <gp/ui/framework/controls/settings_card.h>
#include <gp/ui/framework/controls/text_block.h>
#include <gp/ui/framework/controls/toggle_switch.h>
#include <gp/ui/framework/dpi.h>
#include <gp/ui/framework/i18n.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace gp::ui::framework
{
namespace
{
using namespace metrics;

double Contrast(Color a, Color b)
{
    const auto channel = [](uint8_t byte) {
        const double c = byte / 255.0;
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    const auto value = [&](Color c) {
        EXPECT_EQ(c.a, 255);
        return 0.05 + 0.2126 * channel(c.r) + 0.7152 * channel(c.g) + 0.0722 * channel(c.b);
    };
    const auto ratio = value(a) / value(b);
    return std::max(ratio, 1 / ratio);
}

TEST(AppearanceTokens, SemanticColorsMeetContrastAndRestoreAfterSystemOverride)
{
    using base::config::ColorFromArgb;
    const ContrastColors system{
        {1, 2, 3, 255}, {223, 240, 250, 255}, {217, 255, 0, 255}, {22, 35, 0, 255}, {151, 150, 160, 255}};
    for (const bool dark : {false, true})
    {
        const auto t = Theme::Appearance(dark);
        EXPECT_EQ(t.background, ColorFromArgb(dark ? 0xff171921U : 0xfff6f8fcU));
        EXPECT_EQ(t.accent, ColorFromArgb(dark ? 0xff869dffU : 0xff405febU));
        for (const auto surface : {t.background, t.sidebar, t.cardBackground})
        {
            EXPECT_GE(Contrast(t.text, surface), 4.5);
            EXPECT_GE(Contrast(t.textSecondary, surface), 4.5);
            EXPECT_GE(Contrast(t.focus, surface), 3);
            EXPECT_GE(Contrast(t.controlBorder, surface), 3);
        }
        EXPECT_LT(Contrast(t.accent, t.selection), 4.5);
        EXPECT_GE(Contrast(t.selectedText, t.selection), 4.5);
        for (const auto fill : {t.primary, t.primaryHover, t.primaryPressed})
            EXPECT_GE(Contrast(t.onPrimary, fill), 4.5);
        const auto hc = Theme::Appearance(dark, &system);
        EXPECT_TRUE(hc.highContrast);
        EXPECT_EQ(hc.primary, system.highlight);
        EXPECT_EQ(hc.sidebar, system.window);
        EXPECT_EQ(hc.cardBorder, system.text);
        EXPECT_EQ(hc.textSecondary, system.text);
        EXPECT_EQ(hc.onPrimary, system.highlightedText);
        EXPECT_EQ(hc.selectedText, system.highlightedText);
        EXPECT_EQ(hc.focus, system.text);
        EXPECT_EQ(hc.disabledText, system.disabled);
        EXPECT_EQ(Theme::Appearance(dark).accent, t.accent);
        std::printf("[appearance] dark=%d selected=%.3f secondary=%.3f primary=%.3f\n", dark ? 1 : 0,
                    Contrast(t.selectedText, t.selection), Contrast(t.textSecondary, t.sidebar),
                    Contrast(t.onPrimary, t.primary));
    }
}

TEST(AppearanceTokens, DpiRoundTripsKeepOriginalSizeUntilUserResize)
{
    for (const auto initial : {96U, 120U, 144U, 168U, 192U})
    {
        WindowLength extent;
        Dpi current{initial};
        int pixels = 1037;
        for (int round = 0; round < 100; ++round)
            for (const auto next : {120U, 192U, 96U, 168U, 144U, initial})
            {
                pixels = extent.ScaleTo(pixels, current, Dpi{next});
                EXPECT_EQ(pixels, Dpi{next}.ToPixels(Dpi{initial}.ToDip(1037)));
                current.value = next;
            }
        EXPECT_EQ(pixels, 1037);
        EXPECT_EQ(extent.ScaleTo(811, current, Dpi{192}), Dpi{192}.ToPixels(current.ToDip(811)));
        std::printf("[appearance] dpi=%u roundtrip=%d\n", initial, pixels);
    }
}

TEST(AppearanceTokens, ClientWidthBreakpointsAndMarginsAreInDips)
{
    EXPECT_FLOAT_EQ(Page(1360).rail, 231.2f);
    EXPECT_FLOAT_EQ(Page(1360).margin, 46.24f);
    EXPECT_NEAR(Page(1360).content, 1036.32f, 0.001f);
    EXPECT_NEAR(Page(800).content, 683.6f, 0.001f);
    EXPECT_EQ(Page(0).content, 0);
    EXPECT_EQ(Page(640).margin, 23);
    EXPECT_EQ(Page(850).rail, 62);
    EXPECT_EQ(Page(851).rail, 170);
    EXPECT_EQ(Page(1050).rail, 170);
    EXPECT_EQ(Page(1051).rail, 200);
    EXPECT_EQ(Page(3840).margin, 62);
    EXPECT_EQ(Page(3840).content, 1280);
}

struct Readback final : Canvas
{
    struct LabelRecord
    {
        Rect rect;
        TextStyle style;
        Color color;
    };
    std::vector<LabelRecord> labels;
    Rect focus{};
    Color focusColor{};
    void PushClip(Rect) noexcept override {}
    void PopClip() noexcept override {}
    void Fill(Rect, Color) noexcept override {}
    void Text(std::wstring_view, Rect, float, Color) override {}
    void Label(std::wstring_view text, Rect rect, TextStyle style, Color color) override
    {
        if (!style.icon && !text.empty())
            labels.push_back({rect, style, color});
    }
    void Rounded(Rect rect, float, Color, Color border, float stroke) noexcept override
    {
        if (stroke == kFocus)
        {
            focus = rect;
            focusColor = border;
        }
    }
};

TEST(AppearanceTokens, BilingualExistingSettingWrapsAndMovesActionWithoutLosingFocus)
{
    for (const auto language : {LanguagePreference::ZhCN, LanguagePreference::EnUS})
    {
        I18n table;
        ASSERT_EQ(table.LoadFromResources(nullptr, language), S_OK);
        const auto title = table.Get("settings.general.master_switch.title");
        const auto description = table.Get("settings.general.master_switch.desc");
        SettingsCard card(L"\uE713", title, description);
        ASSERT_EQ(card.AddChild(std::make_unique<ToggleSwitch>()), S_OK);
        auto& toggle = *card.Children()[0];
        ASSERT_TRUE(toggle.Focus(true));
        const auto wide = card.Measure({720, 2000});
        for (const float factor : {1.f, 1.5f, 2.25f})
        {
            const TextScaleScope scope(factor);
            const auto size = card.Measure({220, 2000});
            card.Arrange({0, 0, size.width, size.height});
            Readback canvas;
            card.Render(canvas, Theme::Appearance(false));
            ASSERT_EQ(canvas.labels.size(), 2U);
            const auto& heading = canvas.labels.front();
            const auto& detail = canvas.labels.back();
            EXPECT_EQ(heading.style.size, 14);
            EXPECT_EQ(detail.style.size, 12);
            EXPECT_TRUE(detail.style.wrap);
            EXPECT_FALSE(detail.style.ellipsis);
            EXPECT_GE(detail.rect.y, heading.rect.y + heading.rect.height);
            EXPECT_LE(detail.rect.y + detail.rect.height, toggle.Bounds().y);
            EXPECT_EQ(toggle.Bounds().x + toggle.Bounds().width, 220 - kCardPadding);
            EXPECT_EQ(canvas.focus, toggle.Bounds());
            EXPECT_EQ(card.HitTest({toggle.Bounds().x + 1, toggle.Bounds().y + 1}), &toggle);
            TextBlock reference(description, TextLevel::Caption, true, false);
            EXPECT_EQ(detail.rect.height, reference.Measure({detail.rect.width, 2000}).height);
            EXPECT_GT(size.height, wide.height);
            std::printf("[appearance] lang=%s scale=%.2f row=%.0f details=%.0f actionY=%.0f\n",
                        language == LanguagePreference::ZhCN ? "zh" : "en", factor, size.height, detail.rect.height,
                        toggle.Bounds().y);
        }
        EXPECT_EQ(card.Measure({720, 2000}), wide);
        EXPECT_TRUE(toggle.KeyboardFocused());
    }
}

TEST(AppearanceTokens, TextZoomRestoresNestedScopesAndKeepsTypeHierarchy)
{
    TextBlock title(L"GlassPill", TextLevel::Title);
    const auto normal = title.Measure({1000, 1000});
    {
        const TextScaleScope zoom(2);
        EXPECT_GT(title.Measure({1000, 1000}).height, normal.height);
        {
            const TextScaleScope invalid(std::numeric_limits<float>::quiet_NaN());
            EXPECT_EQ(title.Measure({1000, 1000}), normal);
        }
        EXPECT_EQ(TextScaleScope::Factor(), 2);
    }
    EXPECT_EQ(title.Measure({1000, 1000}), normal);
    EXPECT_EQ(kTitle, 26);
    EXPECT_EQ(kSubtitle, 18);
    EXPECT_EQ(kButtonText, 13);
    EXPECT_EQ(kButton, 35);
    EXPECT_EQ(kCardRadius, 14);
    EXPECT_EQ(kTrack, 38);
    EXPECT_EQ(kTrackHeight, 22);
}

TEST(AppearanceTokens, WrappedNavigationSharesPointerFocusAndSelectionGeometry)
{
    const TextScaleScope zoom(2);
    NavigationView nav({{L"General", L"A"}, {L"Taskbar Transparency", L"B"}});
    const auto size = nav.Measure({146, 900});
    ASSERT_GT(size.height, 2 * kNavRow);
    nav.Arrange({0, 0, size.width, size.height});
    ASSERT_TRUE(nav.Focus(true));
    const Point hit{8, size.height / 2 + 1};
    EXPECT_EQ(nav.RowAt(hit), 1U);
    nav.OnMouse({MouseAction::Down, hit});
    nav.OnMouse({MouseAction::Up, hit});
    EXPECT_EQ(nav.Selected(), 1U);
    EXPECT_FALSE(nav.Advance(1));
    Readback canvas;
    const auto theme = Theme::Appearance(true);
    nav.Render(canvas, theme);
    ASSERT_EQ(canvas.labels.size(), 2U);
    EXPECT_EQ(canvas.labels[1].color, theme.selectedText);
    EXPECT_EQ(canvas.focusColor, theme.focus);
    EXPECT_EQ(canvas.focus.y, size.height / 2);
    EXPECT_TRUE(canvas.focus.Contains(hit));
    EXPECT_EQ(nav.Measure({38, 900}).height, 2 * kNavRow);
}

TEST(AppearanceTokens, LongActionsStackAndReturnToOneLine)
{
    StackPanel actions(Orientation::Adaptive, kGap);
    ASSERT_EQ(actions.AddChild(std::make_unique<Button>(L"Exit Safe Mode")), S_OK);
    ASSERT_EQ(actions.AddChild(std::make_unique<Button>(L"Restart Explorer Now")), S_OK);
    const auto before = actions.Measure({1000, 1000});
    const auto small = actions.Measure({144, 1000});
    actions.Arrange({0, 0, small.width, small.height});
    EXPECT_GT(small.height, before.height);
    EXPECT_LE(actions.Children()[0]->Bounds().height, actions.Children()[1]->Bounds().y);
    EXPECT_LE(small.width, 144);
    EXPECT_EQ(actions.Measure({1000, 1000}), before);
    actions.Arrange({0, 0, before.width, before.height});
    EXPECT_EQ(actions.Children()[0]->Bounds().y, actions.Children()[1]->Bounds().y);
}
} // namespace
} // namespace gp::ui::framework
