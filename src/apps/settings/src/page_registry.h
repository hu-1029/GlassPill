#pragma once

// 设置中心页面注册表：按固定顺序（通用、透明任务栏、诊断、关于）构建并持有全部设置页。

#include "app_context.h"
#include "page.h"

#include <memory>
#include <vector>

namespace gp::apps::settings
{

/// 按约定顺序创建全部设置页实例：0=通用、1=透明任务栏、2=诊断、3=关于。
[[nodiscard]] std::vector<std::unique_ptr<IPage>> CreateDefaultPages(AppContext& context);

} // namespace gp::apps::settings
