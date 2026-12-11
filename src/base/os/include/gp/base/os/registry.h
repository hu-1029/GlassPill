#pragma once

// Windows 注册表键 RAII 封装：支持 32/64 位视图切换、类型化读写、删除与枚举。

#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <wil/resource.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gp::base::os
{

/// 注册表重定向视图选项：Force64 / Force32 分别对应 KEY_WOW64_64KEY / KEY_WOW64_32KEY。
enum class RegView
{
    Default,
    Force64,
    Force32,
};

/// 注册表键 RAII 句柄封装，持有 wil::unique_hkey，仅可移动、不可拷贝。
/// 所有读写删与枚举方法均不抛异常；值不存在时统一返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)。
class RegKey
{
  public:
    /// 构造空（无效）的注册表键对象；永不失败。
    RegKey() noexcept = default;

    /// 接管已打开的 wil::unique_hkey；永不失败。
    explicit RegKey(wil::unique_hkey key) noexcept : m_key(std::move(key)) {}

    RegKey(RegKey&&) noexcept = default;
    RegKey& operator=(RegKey&&) noexcept = default;
    RegKey(const RegKey&) = delete;
    RegKey& operator=(const RegKey&) = delete;

    /// 打开已存在的注册表键。
    /// 失败行为：root 为空返回 E_INVALIDARG，键不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)，
    /// 其余系统错误以对应 HRESULT 返回；永不抛异常。
    [[nodiscard]] static gp::Result<RegKey> Open(HKEY root, std::wstring_view subPath, REGSAM access = KEY_READ,
                                                 RegView view = RegView::Default) noexcept;

    /// 创建或打开指定注册表键（不存在时自动创建中间子键）。
    /// 失败行为：root 为空返回 E_INVALIDARG，权限不足或系统错误返回对应 HRESULT；永不抛异常。
    [[nodiscard]] static gp::Result<RegKey> Create(HKEY root, std::wstring_view subPath, REGSAM access = KEY_ALL_ACCESS,
                                                   RegView view = RegView::Default) noexcept;

    /// 查询内部 HKEY 是否有效；永不失败。
    [[nodiscard]] bool IsValid() const noexcept
    {
        return m_key.is_valid();
    }

    /// 返回底层 HKEY 句柄（无效时为 nullptr）；永不失败。
    [[nodiscard]] HKEY Get() const noexcept
    {
        return m_key.get();
    }

    /// 关闭当前持有的注册表句柄；幂等、永不失败。
    void Close() noexcept
    {
        m_key.reset();
    }

    /// 读取 REG_DWORD 值。
    /// 失败行为：句柄无效返回 E_HANDLE；值不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；
    /// 类型不匹配或其他错误返回对应 Win32 HRESULT；永不抛异常。
    [[nodiscard]] gp::Result<uint32_t> ReadDword(std::wstring_view name) const noexcept;

    /// 读取 REG_QWORD 值。
    /// 失败行为：句柄无效返回 E_HANDLE；值不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；
    /// 类型不匹配或其他错误返回对应 Win32 HRESULT；永不抛异常。
    [[nodiscard]] gp::Result<uint64_t> ReadQword(std::wstring_view name) const noexcept;

    /// 读取 REG_SZ / REG_EXPAND_SZ 字符串值（不自动展开环境变量，自动去除末尾 NUL）。
    /// 失败行为：句柄无效返回 E_HANDLE；值不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；
    /// 内存不足返回 E_OUTOFMEMORY；永不抛异常。
    [[nodiscard]] gp::Result<std::wstring> ReadString(std::wstring_view name) const noexcept;

    /// 读取 REG_MULTI_SZ 多字符串值。
    /// 失败行为：句柄无效返回 E_HANDLE；值不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；
    /// 内存不足返回 E_OUTOFMEMORY；永不抛异常。
    [[nodiscard]] gp::Result<std::vector<std::wstring>> ReadMultiString(std::wstring_view name) const noexcept;

    /// 读取 REG_BINARY 二进制值。
    /// 失败行为：句柄无效返回 E_HANDLE；值不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；
    /// 内存不足返回 E_OUTOFMEMORY；永不抛异常。
    [[nodiscard]] gp::Result<std::vector<std::byte>> ReadBinary(std::wstring_view name) const noexcept;

    /// 写入 REG_DWORD 值。
    /// 失败行为：句柄无效返回 E_HANDLE，写入失败返回对应 Win32 HRESULT；永不抛异常。
    [[nodiscard]] HRESULT WriteDword(std::wstring_view name, uint32_t value) const noexcept;

    /// 写入 REG_QWORD 值。
    /// 失败行为：句柄无效返回 E_HANDLE，写入失败返回对应 Win32 HRESULT；永不抛异常。
    [[nodiscard]] HRESULT WriteQword(std::wstring_view name, uint64_t value) const noexcept;

    /// 写入 REG_SZ 字符串值。
    /// 失败行为：句柄无效返回 E_HANDLE，数据字节数超限返回 E_INVALIDARG，其余错误返回对应 HRESULT；永不抛异常。
    [[nodiscard]] HRESULT WriteString(std::wstring_view name, std::wstring_view value) const noexcept;

    /// 写入 REG_MULTI_SZ 多字符串值。
    /// 失败行为：句柄无效返回 E_HANDLE，数据超限返回 E_INVALIDARG，内存不足返回 E_OUTOFMEMORY；永不抛异常。
    [[nodiscard]] HRESULT WriteMultiString(std::wstring_view name,
                                           const std::vector<std::wstring>& values) const noexcept;

    /// 写入 REG_BINARY 二进制值。
    /// 失败行为：句柄无效返回 E_HANDLE，数据超限返回 E_INVALIDARG，其余错误返回对应 HRESULT；永不抛异常。
    [[nodiscard]] HRESULT WriteBinary(std::wstring_view name, std::span<const std::byte> data) const noexcept;

    /// 删除指定名称的注册表值。
    /// 失败行为：句柄无效返回 E_HANDLE；值不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；永不抛异常。
    [[nodiscard]] HRESULT DeleteValue(std::wstring_view name) const noexcept;

    /// 递归删除指定子键及其全部子树；当 subPath 为空时删除当前键下的所有子键与值。
    /// 失败行为：句柄无效返回 E_HANDLE；子键不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；永不抛异常。
    [[nodiscard]] HRESULT DeleteSubTree(std::wstring_view subPath) const noexcept;

    /// 枚举当前键下的所有值名称。
    /// 失败行为：句柄无效返回 E_HANDLE，系统错误或内存不足返回失败 HRESULT；永不抛异常。
    [[nodiscard]] gp::Result<std::vector<std::wstring>> EnumValueNames() const noexcept;

    /// 枚举当前键下的所有直接子键名称。
    /// 失败行为：句柄无效返回 E_HANDLE，系统错误或内存不足返回失败 HRESULT；永不抛异常。
    [[nodiscard]] gp::Result<std::vector<std::wstring>> EnumSubKeyNames() const noexcept;

  private:
    wil::unique_hkey m_key;
};

} // namespace gp::base::os
