#pragma once

// 进程信息查询、枚举、权限检测与窗口归属进程工具。

#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <string>
#include <string_view>
#include <vector>

namespace gp::base::os
{

/// 查询指定进程 ID 对应的完整可执行文件映像路径（基于 QueryFullProcessImageNameW，动态扩展缓冲区）。
/// 失败行为：pid 为 0 返回 E_INVALIDARG；进程不存在或无访问权限返回对应 Win32 HRESULT；永不抛异常。
[[nodiscard]] gp::Result<std::wstring> GetProcessImagePath(DWORD pid) noexcept;

/// 通过 Toolhelp32 快照按可执行文件名（忽略大小写，如 L"explorer.exe"）查找所有匹配进程的 PID 列表。
/// 失败行为：exeName 为空、快照创建失败或内存不足时返回空向量；永不抛异常。
[[nodiscard]] std::vector<DWORD> FindProcessesByName(std::wstring_view exeName) noexcept;

/// 查询指定进程句柄是否以管理员提升权限运行（基于 OpenProcessToken + TokenElevation）。
/// 失败行为：句柄为空返回 E_INVALIDARG；无权限打开令牌或查询失败返回对应 Win32 HRESULT；永不抛异常。
[[nodiscard]] gp::Result<bool> IsProcessElevated(HANDLE processHandle) noexcept;

/// 获取指定窗口所属的进程 ID（基于 GetWindowThreadProcessId）。
/// 失败行为：窗口句柄无效或为空时返回 0；永不抛异常。
[[nodiscard]] DWORD GetWindowProcessId(HWND hwnd) noexcept;

/// 获取当前进程的可执行文件名（不含目录，如 L"gp_test_base_os.exe"）。
/// 失败行为：路径查询失败或内存不足时返回失败 HRESULT；永不抛异常。
[[nodiscard]] gp::Result<std::wstring> GetCurrentProcessName() noexcept;

} // namespace gp::base::os
