#pragma once

// Win32 / HRESULT 错误码转换、格式化与常见符号名映射工具。

#include <gp/base/core/win32.h>

#include <string>
#include <string_view>

namespace gp::base::core
{

/// 将当前线程的 GetLastError() 转换为 HRESULT。
/// 失败行为：当 GetLastError() 为 0（ERROR_SUCCESS）时返回 E_FAIL，确保结果始终为失败 HRESULT；永不抛异常。
[[nodiscard]] HRESULT HResultFromLastError() noexcept;

/// 将 HRESULT 格式化为可读宽字符串，格式如 L"0x80070005 (拒绝访问。)"。
/// 失败行为：若系统无对应描述文本，仅返回十六进制码 L"0xXXXXXXXX"；若发生内存不足，返回空字符串；永不抛异常。
[[nodiscard]] std::wstring FormatHResult(HRESULT hr) noexcept;

/// 查询常见 HRESULT 对应的英文符号名（如 E_ACCESSDENIED -> "E_ACCESSDENIED"）。
/// 失败行为：未命中内置常见错误码映射表时返回空视图（std::string_view{}）；永不抛异常。
[[nodiscard]] std::string_view HResultName(HRESULT hr) noexcept;

} // namespace gp::base::core
