#pragma once

#include <gp/base/core/win32.h>

#include <string_view>

namespace gp::services::registration
{
/// 只处理本产品的时间戳备份及早期安装包的 GUID 备份，不触碰活动 DLL 或未提交的事务。
[[nodiscard]] HRESULT CleanupRetiredLoaders(std::wstring_view directory) noexcept;

/// 清理当前用户数据。生产调用传入 LocalAppData 和 HKCU，测试使用临时目录与隔离的注册表键。
[[nodiscard]] HRESULT CleanupUserData(std::wstring_view localAppData, HKEY userRoot, bool purge) noexcept;

/// 仅供交互升级提交后显式选择。只请求当前桌面正常退出，不强制结束进程。
[[nodiscard]] HRESULT RestartDesktopShell() noexcept;
} // namespace gp::services::registration
