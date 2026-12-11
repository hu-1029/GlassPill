#pragma once

// base/pe 内部文件 I/O、CRC32 校验与跨进程命名互斥体加锁辅助工具。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <wil/resource.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace gp::base::pe::detail
{

/// 内部跨进程命名互斥体作用域锁（当 mutexName 为空时退化为空操作）。
class ScopedNamedMutex : private gp::base::core::NonMovable
{
  public:
    ScopedNamedMutex() noexcept = default;
    ~ScopedNamedMutex() noexcept;

    /// 创建/打开并锁定指定名称的互斥体（使用当前用户与 SYSTEM 访问控制描述符）。
    /// 失败行为：名称含内嵌空字符返回 E_INVALIDARG；等待超过 timeoutMs 返回 HRESULT_FROM_WIN32(WAIT_TIMEOUT)；
    /// 其余系统错误返回对应 HRESULT；当 mutexName 为空时直接返回 S_OK；永不抛异常。
    [[nodiscard]] HRESULT Acquire(std::wstring_view mutexName, DWORD timeoutMs = 10000U) noexcept;

  private:
    wil::unique_handle m_mutex;
    bool m_locked = false;
};

/// 计算标准 IEEE 802.3 CRC-32 校验值（多项式 0xEDB88320）；永不失败。
[[nodiscard]] uint32_t ComputeCrc32(std::string_view data) noexcept;

/// 以允许并发读、写、原子替换删除（FILE_SHARE_READ | WRITE | DELETE）的共享模式读取整个 UTF-8 文本文件。
/// 失败行为：路径为空返回 E_INVALIDARG；文件不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；
/// 文件超过 64MB 上限返回 HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE)；其余错误返回对应 HRESULT；永不抛异常。
[[nodiscard]] gp::Result<std::string> ReadUtf8File(std::wstring_view path) noexcept;

/// 将 UTF-8 文本先写入同目录唯一临时文件并刷盘，再通过 MoveFileExW 原子替换目标路径（自动创建缺失父目录）。
/// 失败行为：路径为空返回 E_INVALIDARG；写入或替换失败返回对应 HRESULT 并自动清理临时文件；永不抛异常。
[[nodiscard]] HRESULT WriteUtf8FileAtomically(std::wstring_view path, std::string_view content) noexcept;

} // namespace gp::base::pe::detail
