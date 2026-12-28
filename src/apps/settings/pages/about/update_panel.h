#pragma once

#include "app_context.h"

namespace gp::apps::settings
{
void AddUpdatePanel(ui::framework::Element& parent, AppContext& context);
[[nodiscard]] bool SelfTestUpdatePanel(AppContext& context);
} // namespace gp::apps::settings
