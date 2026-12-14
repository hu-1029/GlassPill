#pragma once

// 注册表路径：HKCU\Software\GlassPill（根键 SchemaVersion 与 Revision）
// 使用方：base/config 迁移框架、engine/runtime、apps/host、apps/settings
//
// 契约演化规则（依赖铁律 R7）：
// 1. 新增设置项只能向后追加，禁止修改已发布设置项的 section、key 名称或存储类型。
// 2. 已发布枚举项的底层数值永久冻结，禁止删除或重排；扩展时只能在末尾追加新枚举值。
// 3. 如需结构性变更，必须递增 kSchemaVersion 并在配置迁移器中保留旧版本数据的无损升级路径。

#include <cstdint>
#include <string_view>

namespace gp::contracts::settings
{

/// 当前配置架构版本号；写入注册表根键 SchemaVersion 供迁移框架校验与升级。
inline constexpr uint32_t kSchemaVersion = 1U;

/// 注册表根键中保存架构版本号的键名（与 base/config 迁移框架约定一致）。
inline constexpr std::wstring_view kSchemaVersionKey = L"SchemaVersion";

} // namespace gp::contracts::settings
