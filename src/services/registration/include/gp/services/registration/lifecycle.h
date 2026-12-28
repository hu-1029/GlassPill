#pragma once

#include <gp/base/core/win32.h>

#include <string>
#include <string_view>

namespace gp::services::registration
{
/// MSI 使用与宿主相同的四段版本。保留无版本文件名供内部测试和旧版迁移使用。
[[nodiscard]] std::wstring ResolveLoaderPath(std::wstring_view directory) noexcept;

/// 维护阶段只允许固定文件名或四段数字版本，拒绝路径和退役备份。
[[nodiscard]] bool IsLoaderFileName(std::wstring_view name) noexcept;

/// 只处理本产品的时间戳备份及早期安装包的 GUID 备份，不触碰活动 DLL 或未提交的事务。
[[nodiscard]] HRESULT CleanupRetiredLoaders(std::wstring_view directory) noexcept;

/// 清理当前用户数据。生产调用传入 LocalAppData 和 HKCU，测试使用临时目录与隔离的注册表键。
[[nodiscard]] HRESULT CleanupUserData(std::wstring_view localAppData, HKEY userRoot, bool purge) noexcept;

} // namespace gp::services::registration
