#include "taskbar_transparency_page.h"

#include <gp/ui/framework/controls/info_bar.h>
#include <gp/ui/framework/controls/text_block.h>
#include <gp/ui/framework/i18n.h>

namespace gp::apps::settings
{

using ui::framework::Element;
using ui::framework::InfoBar;
using ui::framework::Severity;
using ui::framework::TextBlock;
using ui::framework::TextLevel;
using ui::framework::Tr;

TaskbarTransparencyPage::TaskbarTransparencyPage(AppContext& context) noexcept : m_context(context)
{
    (void)m_context;
}

std::wstring TaskbarTransparencyPage::Title() const
{
    return Tr("settings.nav.taskbar");
}

std::wstring TaskbarTransparencyPage::Icon() const
{
    return L"\uE790";
}

void TaskbarTransparencyPage::BuildContent(Element& root)
{
    AddChildElement<TextBlock>(root, Tr("settings.taskbar.title"), TextLevel::Title);
    AddChildElement<InfoBar>(root, Severity::Info, Tr("settings.taskbar.placeholder_notice"));
}

} // namespace gp::apps::settings
