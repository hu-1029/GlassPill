#pragma once

// 设置数据结构版本迁移框架：按版本号逐步迁移并持久化 "SchemaVersion"。

#include <gp/base/config/config_store.h>
#include <gp/base/core/win32.h>

#include <cstdint>
#include <functional>
#include <map>

namespace gp::base::config
{

/// 存储在根键下的设置架构版本号描述符（DWORD）。
inline constexpr Setting<uint32_t> kSchemaVersionSetting{L"", L"SchemaVersion", 0U};

/// 设置版本顺序迁移执行器。
/// 注册从 fromVersion → fromVersion + 1 的幂等迁移函数，Run 时读取根键 "SchemaVersion" 并依次推进至目标版本；
/// 每步成功后立即写回新版本号，任一步失败则立即停止并返回该错误（不回滚已完成步骤）。
class MigrationRunner
{
  public:
    using MigrationStep = std::function<HRESULT(ConfigStore&)>;

    /// 注册从 fromVersion 迁移到 fromVersion + 1 的迁移步骤（重复注册同一版本将覆盖旧步骤）。
    /// 失败行为：内存不足时静默忽略，永不抛异常。
    void Register(uint32_t fromVersion, MigrationStep step) noexcept;

    /// 将 store 中的配置从当前记录的 "SchemaVersion" 逐步迁移到 currentSchemaVersion。
    /// 行为说明：
    /// - 若已是最新版本（>= currentSchemaVersion），直接返回 S_OK 且不执行任何步骤；
    /// - 若全新存储中尚未写入 "SchemaVersion" 且未注册 0 号迁移，则直接写入 currentSchemaVersion 并返回 S_OK；
    /// - 某步迁移缺失时返回 HRESULT_FROM_WIN32(ERROR_NOT_FOUND)；某步执行失败时版本号停留在失败前并返回该错误。
    /// 永不抛异常。
    [[nodiscard]] HRESULT Run(ConfigStore& store, uint32_t currentSchemaVersion) const noexcept;

  private:
    std::map<uint32_t, MigrationStep> m_steps;
};

} // namespace gp::base::config
