#pragma once

// 透明任务栏功能模块的唯一公开头文件：仅向 apps/loader 暴露无状态工厂函数。

#include <gp/engine/runtime/feature.h>

#include <memory>

namespace gp::features::taskbar_transparency
{

/// 创建透明任务栏功能模块（IFeature）实例。
[[nodiscard]] std::unique_ptr<engine::runtime::IFeature> CreateTaskbarTransparencyFeature();

} // namespace gp::features::taskbar_transparency
