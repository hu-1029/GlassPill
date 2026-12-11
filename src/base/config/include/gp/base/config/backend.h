#pragma once

// 设置存储后端抽象接口与注册表 / 内存后端工厂函数。

#include <gp/base/config/value.h>
#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <memory>
#include <string>
#include <string_view>

namespace gp::base::config
{

/// 设置存储后端抽象接口；section 为空表示根键，非空表示根键下的分区子键。
struct IConfigBackend
{
    virtual ~IConfigBackend() noexcept = default;

    /// 读取指定分区与键名的原始配置值。
    /// 失败行为：键不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)，类型不支持返回 ERROR_DATATYPE_MISMATCH。
    [[nodiscard]] virtual gp::Result<ConfigValue> Read(std::wstring_view section,
                                                       std::wstring_view key) const noexcept = 0;

    /// 写入指定分区与键名的配置值（分区不存在时自动创建）。
    /// 失败行为：权限不足、路径非法或内存不足时返回失败 HRESULT；永不抛异常。
    [[nodiscard]] virtual HRESULT Write(std::wstring_view section, std::wstring_view key,
                                        const ConfigValue& value) noexcept = 0;

    /// 删除指定分区与键名的配置项。
    /// 失败行为：项不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)，其余错误返回对应 HRESULT；永不抛异常。
    [[nodiscard]] virtual HRESULT Delete(std::wstring_view section, std::wstring_view key) noexcept = 0;
};

/// 创建基于 Windows 注册表的设置后端；每个非空 section 对应 rootPath 下的直接子键。
/// 失败行为：内存不足时返回 nullptr；不在此处立即访问注册表，永不抛异常。
[[nodiscard]] std::unique_ptr<IConfigBackend> CreateRegistryBackend(HKEY root, std::wstring rootPath) noexcept;

/// 创建线程安全的内存设置后端（主要用于单元测试与离线场景）。
/// 失败行为：内存不足时返回 nullptr；永不抛异常。
[[nodiscard]] std::unique_ptr<IConfigBackend> CreateMemoryBackend() noexcept;

} // namespace gp::base::config
