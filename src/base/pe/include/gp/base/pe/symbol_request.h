#pragma once

// 跨进程符号解析请求文件（GPSYMREQ 1）读写、去重追加与原子清空接口。

#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gp::base::pe
{

/// 单条待宿主解析的符号请求项。
struct SymbolRequest
{
    std::wstring modulePath;
    std::wstring cacheKey;
    std::string symbolName;

    [[nodiscard]] bool operator==(const SymbolRequest& other) const noexcept = default;
};

/// 读取请求文件（UTF-8 无 BOM，首行 "GPSYMREQ 1"，每行 "<模块完整路径>\t<cacheKey>\t<symbolName>"）。
/// 若文件尚不存在或仅含头部则返回空向量 Ok({})；当 mutexName 非空时在读取期间持有命名互斥体。
/// 失败行为：path 为空返回 E_INVALIDARG；首行头部或数据行格式损坏返回 HRESULT_FROM_WIN32(ERROR_INVALID_DATA)；
/// 其余 I/O 错误返回对应 HRESULT；永不抛异常。
[[nodiscard]] gp::Result<std::vector<SymbolRequest>> ReadRequests(std::wstring_view path,
                                                                  std::wstring_view mutexName = {}) noexcept;

/// 向请求文件原子追加一组符号请求项，自动对已有记录及本次批次内的重复项
/// （按模块路径忽略大小写 + cacheKey + symbolName）执行去重。
/// 当 mutexName 非空时全程持有命名互斥体，并通过同目录临时文件 + MoveFileExW 原子替换。
/// 失败行为：path 为空或任一项含空字段/制表符/换行符时返回 E_INVALIDARG；其余系统错误返回对应 HRESULT；永不抛异常。
[[nodiscard]] HRESULT AppendRequests(std::wstring_view path, std::span<const SymbolRequest> items,
                                     std::wstring_view mutexName = {}) noexcept;

/// 清空符号请求文件（若文件已存在则原子重置为空头部文件；若文件不存在则直接返回 S_OK）。
/// 当 mutexName 非空时全程持有命名互斥体。
/// 失败行为：path 为空返回 E_INVALIDARG；互斥体超时或磁盘错误返回对应 HRESULT；永不抛异常。
[[nodiscard]] HRESULT ClearRequests(std::wstring_view path, std::wstring_view mutexName = {}) noexcept;

} // namespace gp::base::pe
