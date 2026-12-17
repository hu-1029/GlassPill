#include "settings_shell.h"

#include <gp/ui/framework/controls/text_block.h>
#include <gp/ui/framework/i18n.h>
#include <gp/ui/framework/metrics.h>

#include "app_context.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace gp::apps::settings
{

using ui::framework::Canvas;
using ui::framework::Choice;
using ui::framework::Element;
using ui::framework::NavigationView;
using ui::framework::Orientation;
using ui::framework::Rect;
using ui::framework::ScrollViewer;
using ui::framework::Size;
using ui::framework::StackPanel;
using ui::framework::TextBlock;
using ui::framework::TextLevel;
using ui::framework::Theme;
using ui::framework::Tr;
using namespace ui::framework::metrics;

SettingsShell::SettingsShell(std::vector<std::unique_ptr<IPage>> pages) : m_pages(std::move(pages))
{
    auto& rail = AddChildElement<StackPanel>(*this, Orientation::Vertical, kSection);
    AddChildElement<TextBlock>(rail, L"GlassPill", TextLevel::Subtitle);

    std::vector<Choice> choices;
    choices.reserve(m_pages.size());
    for (const auto& page : m_pages)
    {
        choices.push_back(Choice{page->Title(), page->Icon()});
    }

    m_nav = &AddChildElement<NavigationView>(rail, std::move(choices));
    m_nav->SetAccessibleName(Tr("settings.app.title"));

    m_pagesHost = &AddChildElement<Element>(*this);
    for (const auto& page : m_pages)
    {
        auto& scroll = AddChildElement<ScrollViewer>(*m_pagesHost);
        auto& content = AddChildElement<StackPanel>(scroll, Orientation::Vertical, kInset);
        page->BuildContent(content);
        scroll.SetVisible(false);
    }

    m_nav->onChanged = [this](size_t index) { ActivatePage(index); };
    if (!m_pages.empty())
    {
        ActivatePage(0U);
    }
}

SettingsShell::~SettingsShell()
{
    Shutdown();
}

void SettingsShell::ActivatePage(size_t index)
{
    if (index >= m_pages.size() || index == m_activeIndex)
    {
        return;
    }

    if (m_activeIndex < m_pages.size())
    {
        m_pages[m_activeIndex]->OnHidden();
    }

    m_activeIndex = index;
    const auto children = m_pagesHost->Children();
    for (size_t i = 0U; i < children.size(); ++i)
    {
        children[i]->SetVisible(i == index);
    }

    m_pages[m_activeIndex]->OnShown();
    Invalidate();
}

void SettingsShell::RunSelfTestLayout()
{
    const Size viewport{kPageWidth, kPageHeight};
    const Rect bounds{0.0f, 0.0f, kPageWidth, kPageHeight};
    for (size_t i = 0U; i < m_pages.size(); ++i)
    {
        ActivatePage(i);
        (void)Measure(viewport);
        Arrange(bounds);
    }
    Shutdown();
}

void SettingsShell::Shutdown() noexcept
{
    if (m_activeIndex < m_pages.size())
    {
        try
        {
            m_pages[m_activeIndex]->OnHidden();
        }
        catch (...)
        {
        }
        m_activeIndex = static_cast<size_t>(-1);
    }
}

Size SettingsShell::OnMeasure(Size available)
{
    if (Children().size() < 2U)
    {
        return available;
    }
    (void)Children()[0]->Measure({kSidebar - kSection, available.height});
    (void)Children()[1]->Measure({std::max(0.0f, available.width - kSidebar - 2.0f * kSection),
                                  std::max(0.0f, available.height - 2.0f * kSection)});
    return available;
}

void SettingsShell::OnArrange(Rect rect)
{
    if (Children().size() < 2U)
    {
        return;
    }
    const float height = std::max(0.0f, rect.height - 2.0f * kSection);
    Children()[0]->Arrange({rect.x + kPadding, rect.y + kSection, kSidebar - kSection, height});
    Children()[1]->Arrange({rect.x + kSidebar + kSection, rect.y + kSection,
                            std::max(0.0f, rect.width - kSidebar - 2.0f * kSection), height});
}

void SettingsShell::OnRender(Canvas& canvas, const Theme& theme)
{
    const Rect rect = Bounds();
    canvas.Rounded({rect.x + kSidebar, rect.y, std::max(0.0f, rect.width - kSidebar), rect.height}, kCardRadius,
                   theme.cardBackground, theme.cardBorder, kStroke);
}

} // namespace gp::apps::settings
