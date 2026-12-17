#include "page_registry.h"

#include "about/about_page.h"
#include "diagnostics/diagnostics_page.h"
#include "general/general_page.h"
#include "taskbar_transparency/taskbar_transparency_page.h"

#include <memory>

namespace gp::apps::settings
{

std::vector<std::unique_ptr<IPage>> CreateDefaultPages(AppContext& context)
{
    std::vector<std::unique_ptr<IPage>> pages;
    pages.reserve(4U);
    pages.push_back(std::make_unique<GeneralPage>(context));
    pages.push_back(std::make_unique<TaskbarTransparencyPage>(context));
    pages.push_back(std::make_unique<DiagnosticsPage>(context));
    pages.push_back(std::make_unique<AboutPage>(context));
    return pages;
}

} // namespace gp::apps::settings
