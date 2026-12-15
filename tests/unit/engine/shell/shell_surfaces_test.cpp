#include <gp/engine/shell/shell_surfaces.h>

#include <gtest/gtest.h>

#include <array>

namespace
{

using gp::engine::shell::DefaultSurfaceWindowRules;
using gp::engine::shell::IdentifySurface;
using gp::engine::shell::IsSurfaceVisible;
using gp::engine::shell::IsSurfaceWindow;
using gp::engine::shell::MatchesSurface;
using gp::engine::shell::MatchesSurfaceRule;
using gp::engine::shell::ShellSurface;
using gp::engine::shell::SurfaceWindowRule;
using gp::engine::shell::WindowIdentity;

TEST(ShellSurfacesTest, DefaultRulesMatchKnownSurfacesCaseInsensitively)
{
    const WindowIdentity startMenu{L"startmenuexperiencehost.exe", L"windows.ui.core.corewindow", L"Start"};
    EXPECT_TRUE(MatchesSurface(startMenu, ShellSurface::StartMenu));
    EXPECT_FALSE(MatchesSurface(startMenu, ShellSurface::Search));
    EXPECT_EQ(ShellSurface::StartMenu, IdentifySurface(startMenu));

    const WindowIdentity search{L"SearchHost.exe", L"Windows.UI.Core.CoreWindow", L"Search"};
    EXPECT_TRUE(MatchesSurface(search, ShellSurface::Search));
    EXPECT_EQ(ShellSurface::Search, IdentifySurface(search));

    const WindowIdentity taskView{L"EXPLORER.EXE", L"XamlExplorerHostIslandWindow", L""};
    EXPECT_TRUE(MatchesSurface(taskView, ShellSurface::TaskView));
    EXPECT_EQ(ShellSurface::TaskView, IdentifySurface(taskView));

    const WindowIdentity actionCenter{L"ShellExperienceHost.exe", L"Windows.UI.Core.CoreWindow", L""};
    EXPECT_TRUE(MatchesSurface(actionCenter, ShellSurface::ActionCenter));
    EXPECT_EQ(ShellSurface::ActionCenter, IdentifySurface(actionCenter));

    const WindowIdentity widgets{L"Widgets.exe", L"Windows.UI.Core.CoreWindow", L""};
    EXPECT_TRUE(MatchesSurface(widgets, ShellSurface::Widgets));
    EXPECT_EQ(ShellSurface::Widgets, IdentifySurface(widgets));
}

TEST(ShellSurfacesTest, RejectsUnrelatedOrPartialMatches)
{
    const WindowIdentity notepad{L"notepad.exe", L"Notepad", L"Untitled - Notepad"};
    EXPECT_EQ(std::nullopt, IdentifySurface(notepad));
    EXPECT_FALSE(MatchesSurface(notepad, ShellSurface::StartMenu));

    const WindowIdentity wrongClass{L"StartMenuExperienceHost.exe", L"ApplicationFrameWindow", L""};
    EXPECT_FALSE(MatchesSurface(wrongClass, ShellSurface::StartMenu));
    EXPECT_EQ(std::nullopt, IdentifySurface(wrongClass));

    const WindowIdentity wrongProcess{L"other.exe", L"Windows.UI.Core.CoreWindow", L""};
    EXPECT_EQ(std::nullopt, IdentifySurface(wrongProcess));
}

TEST(ShellSurfacesTest, SupportsOptionalWindowTitleMatching)
{
    constexpr std::array<SurfaceWindowRule, 2> kCustomRules = {{
        SurfaceWindowRule{ShellSurface::StartMenu, L"CustomHost.exe", L"CoreClass", L"Start Panel"},
        SurfaceWindowRule{ShellSurface::Search, L"CustomHost.exe", L"CoreClass", L"Search Panel"},
    }};

    const WindowIdentity startWin{L"CustomHost.exe", L"CoreClass", L"start panel"};
    const WindowIdentity searchWin{L"CustomHost.exe", L"CoreClass", L"Search Panel"};
    const WindowIdentity untitledWin{L"CustomHost.exe", L"CoreClass", L""};

    EXPECT_TRUE(MatchesSurfaceRule(startWin, kCustomRules[0]));
    EXPECT_FALSE(MatchesSurfaceRule(startWin, kCustomRules[1]));
    EXPECT_EQ(ShellSurface::StartMenu, IdentifySurface(startWin, kCustomRules));
    EXPECT_EQ(ShellSurface::Search, IdentifySurface(searchWin, kCustomRules));
    EXPECT_EQ(std::nullopt, IdentifySurface(untitledWin, kCustomRules));
}

TEST(ShellSurfacesTest, DefaultRuleTableCoversAllSurfaceKinds)
{
    const auto rules = DefaultSurfaceWindowRules();
    ASSERT_FALSE(rules.empty());

    const auto hasSurface = [&](ShellSurface surface) {
        for (const SurfaceWindowRule& rule : rules)
        {
            if (rule.surface == surface)
            {
                return true;
            }
        }
        return false;
    };

    EXPECT_TRUE(hasSurface(ShellSurface::StartMenu));
    EXPECT_TRUE(hasSurface(ShellSurface::Search));
    EXPECT_TRUE(hasSurface(ShellSurface::TaskView));
    EXPECT_TRUE(hasSurface(ShellSurface::ActionCenter));
    EXPECT_TRUE(hasSurface(ShellSurface::Widgets));
}

TEST(ShellSurfacesTest, SafeWithNullHandleAndHeadlessEnvironment)
{
    EXPECT_FALSE(IsSurfaceWindow(nullptr, ShellSurface::StartMenu));
    EXPECT_FALSE(IsSurfaceWindow(nullptr, ShellSurface::Search));
    (void)IsSurfaceVisible(ShellSurface::StartMenu);
    (void)IsSurfaceVisible(ShellSurface::TaskView);
}

} // namespace
