#pragma once

// 基于命名管道的长度前缀（4 字节小端长度 + 负载）双向消息帧通道：上限 64KB，仅接受本机当前用户连接。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <wil/resource.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gp::base::ipc
{

/// 单条管道消息允许的最大负载字节数（64KB = 65536 字节）。
inline constexpr size_t kMaxPipeMessageBytes = 64U * 1024U;

/// 已建立连接的双向命名管道消息帧端点（服务端 Accept 或客户端 Connect 成功后返回）。
/// 线上格式为 4 字节 uint32_t 负载长度前缀 + 原始字节流，内部采用重叠 I/O 实现精确超时与安全取消。
class PipeConnection : private gp::base::core::NonCopyable
{
  public:
    /// 构造空（未连接）管道连接对象；永不失败。
    PipeConnection() noexcept = default;

    /// 接管已连接并启用 FILE_FLAG_OVERLAPPED 的命名管道句柄；永不失败。
    explicit PipeConnection(wil::unique_handle pipe) noexcept;

    PipeConnection(PipeConnection&&) noexcept = default;
    PipeConnection& operator=(PipeConnection&&) noexcept = default;
    ~PipeConnection() noexcept = default;

    /// 发送一条长度前缀消息帧（0 ~ 64KB）。
    /// 失败行为：连接无效返回 E_HANDLE；data.size() 超过 64KB 返回
    /// HRESULT_FROM_WIN32(ERROR_MESSAGE_EXCEEDS_MAX_SIZE)；对端断开或写入失败返回对应 HRESULT；永不抛异常。
    [[nodiscard]] HRESULT Send(std::span<const std::byte> data, DWORD timeoutMs = INFINITE) noexcept;

    /// 在 timeoutMs 毫秒内接收一条完整消息帧。
    /// 失败行为：连接无效返回 E_HANDLE；超时返回 HRESULT_FROM_WIN32(WAIT_TIMEOUT)（未消费帧字节时连接仍可用）；
    /// 帧头声明长度超过 64KB 返回 HRESULT_FROM_WIN32(ERROR_MESSAGE_EXCEEDS_MAX_SIZE) 并关闭连接；
    /// 对端关闭返回 HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE)；永不抛异常。
    [[nodiscard]] gp::Result<std::vector<std::byte>> Receive(DWORD timeoutMs = INFINITE) noexcept;

    /// 查询连接句柄当前是否有效；永不失败。
    [[nodiscard]] bool IsValid() const noexcept
    {
        return m_pipe.is_valid();
    }

    /// 关闭当前管道连接；幂等、永不失败。
    void Close() noexcept;

  private:
    wil::unique_handle m_pipe;
    wil::unique_handle m_readEvent;
    wil::unique_handle m_writeEvent;
};

/// 命名管道消息服务端：绑定安全描述符（仅当前用户与 SYSTEM）与 PIPE_REJECT_REMOTE_CLIENTS，支持超时接受连接。
class PipeServer : private gp::base::core::NonCopyable
{
  public:
    PipeServer() noexcept = default;
    PipeServer(PipeServer&&) noexcept = default;
    PipeServer& operator=(PipeServer&&) noexcept = default;
    ~PipeServer() noexcept;

    /// 在指定管道名上开始监听（若传入未带 "\\.\pipe\" 前缀的逻辑名称如 L"Local\..."，会自动补全为本机命名管道路径）。
    /// 内部使用 FILE_FLAG_FIRST_PIPE_INSTANCE 防止管道名抢注，并绑定仅当前用户与 SYSTEM 可访问的 SDDL 描述符。
    /// 失败行为：名称为空返回 E_INVALIDARG；同名管道已被占用返回 E_ACCESSDENIED；其余错误返回对应 HRESULT；永不抛异常。
    [[nodiscard]] HRESULT Listen(std::wstring_view name) noexcept;

    /// 在 timeoutMs 毫秒内等待并接受一个客户端连接，成功后自动补充下一个待命管道实例以支持连续 Accept。
    /// 失败行为：未调用 Listen 返回 E_HANDLE；超时返回 HRESULT_FROM_WIN32(WAIT_TIMEOUT)（仍可继续 Accept）；
    /// 其余系统错误返回对应 HRESULT；永不抛异常。
    [[nodiscard]] gp::Result<PipeConnection> Accept(DWORD timeoutMs = INFINITE) noexcept;

    /// 查询服务端当前是否处于有效监听状态；永不失败。
    [[nodiscard]] bool IsListening() const noexcept
    {
        return m_pendingPipe.is_valid();
    }

    /// 停止监听并释放待命管道实例与安全描述符资源；幂等、永不失败。
    void Close() noexcept;

  private:
    [[nodiscard]] gp::Result<wil::unique_handle> CreatePipeInstance(bool firstInstance) noexcept;

    std::wstring m_fullPipeName;
    wil::unique_hlocal_security_descriptor m_securityDescriptor;
    wil::unique_handle m_pendingPipe;
    wil::unique_handle m_acceptEvent;
};

/// 命名管道消息客户端连接工厂。
class PipeClient
{
  public:
    PipeClient() = delete;

    /// 连接到指定名称的本机命名管道（自动兼容完整 "\\.\pipe\..." 路径或无前缀逻辑名称）。
    /// 失败行为：名称为空返回 E_INVALIDARG；服务端未监听返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；
    /// 实例繁忙且等待超过 timeoutMs 返回 HRESULT_FROM_WIN32(WAIT_TIMEOUT)；权限被拒返回 E_ACCESSDENIED；永不抛异常。
    [[nodiscard]] static gp::Result<PipeConnection> Connect(std::wstring_view name,
                                                            DWORD timeoutMs = INFINITE) noexcept;
};

} // namespace gp::base::ipc
