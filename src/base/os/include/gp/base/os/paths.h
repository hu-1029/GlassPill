#pragma once

// 系统已知目录查询、递归目录创建与路径拼接工具。

#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <concepts>
#include <shlobj.h>
#include <string>
#include <string_view>

namespace gp::base::os
{

/// 查询 Windows 已知目录路径（基于 SHGetKnownFolderPath）。
/// 失败行为：系统 API 调用失败返回对应 HRESULT，内存不足返回 E_OUTOFMEMORY；永不抛异常。
[[nodiscard]] gp::Result<std::wstring> GetKnownFolder(REFKNOWNFOLDERID folderId) noexcept;

/// 递归确保指定目录存在（逐级创建缺失的父目录），成功时返回规范化后的目录路径。
/// 失败行为：path 为空返回 E_INVALIDARG；目标路径已被同名文件占用返回 HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)；
/// 权限不足或路径非法返回对应 Win32 HRESULT；永不抛异常。
[[nodiscard]] gp::Result<std::wstring> EnsureDirectory(std::wstring_view path) noexcept;

namespace detail
{

/// 将单个路径片段追加到基础路径中，自动规范边界分隔符（'\\' 与 '/'），永不抛异常。
void AppendPathSegment(std::wstring& base, std::wstring_view segment) noexcept;

} // namespace detail

/// 将任意数量的路径片段拼接为完整 Windows 路径，自动去重多余边界分隔符并忽略空片段。
/// 失败行为：无参数或全为空片段时返回空字符串；内存不足时返回空字符串；永不抛异常。
template <class... Parts>
    requires(std::convertible_to<Parts, std::wstring_view> && ...)
[[nodiscard]] std::wstring JoinPath(const Parts&... parts) noexcept
{
    try
    {
        std::wstring result;
        (detail::AppendPathSegment(result, std::wstring_view(parts)), ...);
        return result;
    }
    catch (...)
    {
        return {};
    }
}

} // namespace gp::base::os
