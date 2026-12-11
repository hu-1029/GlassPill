#pragma once

// 跨进程内核对象安全描述符生成工具：基于 SDDL 限制仅当前进程所属用户 SID 与 SYSTEM 完全访问。

#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <wil/resource.h>

namespace gp::base::ipc
{

/// 创建仅允许当前用户 SID 与本地 SYSTEM（NT AUTHORITY\SYSTEM）完全访问（GA）的保护型 DACL 安全描述符。
/// 返回的描述符采用自相对格式，由 LocalFree 释放，可直接赋值给 SECURITY_ATTRIBUTES::lpSecurityDescriptor。
/// 失败行为：进程令牌查询失败、SID 转换失败、SDDL 解析失败或内存不足时返回对应失败 HRESULT；永不抛异常。
[[nodiscard]] gp::Result<wil::unique_hlocal_security_descriptor> CreateCurrentUserOnlyDescriptor() noexcept;

} // namespace gp::base::ipc
