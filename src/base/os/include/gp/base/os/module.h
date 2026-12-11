#pragma once

// 模块句柄与路径查询工具（支持超过 MAX_PATH 的长路径）。

#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <string>

namespace gp::base::os
{

/// 返回当前链接单元（所在 EXE 或 DLL）自身的 HMODULE（基于链接器符号 __ImageBase）。
/// 永不失败、永不抛异常。
[[nodiscard]] HMODULE GetCurrentModule() noexcept;

/// 获取指定模块的完整文件路径；当 module 为 nullptr 时返回当前进程可执行文件路径。
/// 内部动态扩展路径缓冲区，不受 MAX_PATH 限制。
/// 失败行为：模块无效、缓冲区达上限或内存不足时返回失败 HRESULT；永不抛异常。
[[nodiscard]] gp::Result<std::wstring> GetModulePath(HMODULE module) noexcept;

/// 获取指定模块所在目录路径（不含末尾分隔符，根目录如 L"C:\\" 除外）。
/// 失败行为：同 GetModulePath，若路径不含目录分隔符则返回 HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND)；永不抛异常。
[[nodiscard]] gp::Result<std::wstring> GetModuleDirectory(HMODULE module) noexcept;

} // namespace gp::base::os
