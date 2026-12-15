#pragma once

// 模块私有：带 TTL 与容量上限的线程安全 PID -> 进程文件名缓存，避免高频窗口识别时反复打开进程。

#include <gp/base/core/win32.h>

#include <string>

namespace gp::engine::shell::detail
{

/// 查询指定 PID 对应的进程文件名（不含目录，如 L"explorer.exe"），结果在缓存有效期内直接复用。
/// 失败行为：pid 为 0、进程已退出、无权限访问或内存不足时返回空字符串；线程安全，永不抛异常。
[[nodiscard]] std::wstring GetCachedProcessName(DWORD pid) noexcept;

} // namespace gp::engine::shell::detail
