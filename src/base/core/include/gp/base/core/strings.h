#pragma once

// 编码转换、区域无关大小写比较/变换、修剪切分与 GUID 格式化解析工具。
// 所有函数均保证 noexcept，对超过 INT_MAX 的超长输入一律返回失败/空值而非截断。

#include <gp/base/core/win32.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gp::base::core
{

/// 将 UTF-8 字符串转换为 UTF-16 宽字符串（基于 MultiByteToWideChar + MB_ERR_INVALID_CHARS）。
/// 失败行为：空输入、包含非法 UTF-8 字节序列、长度超过 INT_MAX 或内存不足时返回空字符串，绝不抛异常。
[[nodiscard]] std::wstring Utf8ToWide(std::string_view utf8) noexcept;

/// 将 UTF-16 宽字符串转换为 UTF-8 字符串（基于 WideCharToMultiByte + WC_ERR_INVALID_CHARS）。
/// 失败行为：空输入、包含孤立代理项等非法 UTF-16 序列、长度超过 INT_MAX 或内存不足时返回空字符串，绝不抛异常。
[[nodiscard]] std::string WideToUtf8(std::wstring_view wide) noexcept;

/// 对两个宽字符串执行区域无关的忽略大小写相等比较（基于 CompareStringOrdinal）。
/// 失败行为：长度不相等、长度超过 INT_MAX 或系统 API 调用失败时返回 false；永不抛异常。
[[nodiscard]] bool EqualsIgnoreCase(std::wstring_view lhs, std::wstring_view rhs) noexcept;

/// 判断宽字符串 text 是否以 prefix 开头（区分大小写）。
/// 失败行为：prefix 比 text 长或不匹配时返回 false；prefix 为空时返回 true；永不抛异常。
[[nodiscard]] bool StartsWith(std::wstring_view text, std::wstring_view prefix) noexcept;

/// 判断宽字符串 text 是否以 prefix 开头（忽略大小写，区域无关）。
/// 失败行为：prefix 比 text 长、长度超过 INT_MAX 或不匹配时返回 false；prefix 为空时返回 true；永不抛异常。
[[nodiscard]] bool StartsWithIgnoreCase(std::wstring_view text, std::wstring_view prefix) noexcept;

/// 判断宽字符串 text 是否以 suffix 结尾（区分大小写）。
/// 失败行为：suffix 比 text 长或不匹配时返回 false；suffix 为空时返回 true；永不抛异常。
[[nodiscard]] bool EndsWith(std::wstring_view text, std::wstring_view suffix) noexcept;

/// 判断宽字符串 text 是否以 suffix 结尾（忽略大小写，区域无关）。
/// 失败行为：suffix 比 text 长、长度超过 INT_MAX 或不匹配时返回 false；suffix 为空时返回 true；永不抛异常。
[[nodiscard]] bool EndsWithIgnoreCase(std::wstring_view text, std::wstring_view suffix) noexcept;

/// 去除宽字符串首尾 ASCII 空白字符（空格、制表符、换行、回车、垂直制表、换页），返回原字符串的切片视图。
/// 失败行为：若全为空白则返回空视图；不分配内存、永不抛异常。
[[nodiscard]] std::wstring_view Trim(std::wstring_view text) noexcept;

/// 去除窄字符串首尾 ASCII 空白字符（空格、制表符、换行、回车、垂直制表、换页），返回原字符串的切片视图。
/// 失败行为：若全为空白则返回空视图；不分配内存、永不抛异常。
[[nodiscard]] std::string_view Trim(std::string_view text) noexcept;

/// 按单字符分隔符切分宽字符串，返回指向原字符串缓冲区的切片列表。
/// 失败行为：空输入或内存不足时返回空向量；skipEmpty 为 true 时跳过空片段；永不抛异常。
[[nodiscard]] std::vector<std::wstring_view> Split(std::wstring_view text, wchar_t delimiter,
                                                   bool skipEmpty = false) noexcept;

/// 按单字符分隔符切分窄字符串，返回指向原字符串缓冲区的切片列表。
/// 失败行为：空输入或内存不足时返回空向量；skipEmpty 为 true 时跳过空片段；永不抛异常。
[[nodiscard]] std::vector<std::string_view> Split(std::string_view text, char delimiter,
                                                  bool skipEmpty = false) noexcept;

/// 将宽字符串转换为小写（基于 LCMapStringEx + LOCALE_NAME_INVARIANT，不受系统区域设置影响）。
/// 失败行为：空输入、长度超过 INT_MAX、API 调用失败或内存不足时返回空字符串；永不抛异常。
[[nodiscard]] std::wstring ToLower(std::wstring_view text) noexcept;

/// 将 GUID 格式化为标准大写花括号形式：L"{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}"。
/// 失败行为：若发生内存不足返回空字符串；不依赖 COM/ole32，永不抛异常。
[[nodiscard]] std::wstring FormatGuid(const GUID& guid) noexcept;

/// 解析 GUID 字符串，支持带花括号 "{...}" 与不带花括号两种标准 36/38 字符十六进制格式（不区分大小写）。
/// 失败行为：格式不符、括号不配对、含非法字符或有多余前后缀时返回 std::nullopt；不依赖 COM/ole32，永不抛异常。
[[nodiscard]] std::optional<GUID> ParseGuid(std::wstring_view text) noexcept;

} // namespace gp::base::core
