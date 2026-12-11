#pragma once

// 跨进程命名同步内核对象封装：NamedEvent、NamedMutex 与多句柄等待辅助函数 WaitAny。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>

#include <wil/resource.h>

#include <span>
#include <string_view>
#include <utility>

namespace gp::base::ipc
{

/// 内核同步对象等待结果分类。
enum class WaitResult
{
    Signaled,
    Timeout,
    Abandoned,
    Failed,
};

/// 跨进程命名事件（Event）RAII 封装；创建时默认应用仅当前用户与 SYSTEM 可访问的安全描述符。
class NamedEvent : private gp::base::core::NonCopyable
{
  public:
    /// 构造空（无效）事件对象；永不失败。
    NamedEvent() noexcept = default;

    NamedEvent(NamedEvent&& other) noexcept
        : m_handle(std::move(other.m_handle)), m_alreadyExisted(std::exchange(other.m_alreadyExisted, false))
    {
    }

    NamedEvent& operator=(NamedEvent&& other) noexcept
    {
        if (this != &other)
        {
            Close();
            m_handle = std::move(other.m_handle);
            m_alreadyExisted = std::exchange(other.m_alreadyExisted, false);
        }
        return *this;
    }

    ~NamedEvent() noexcept = default;

    /// 创建或打开指定名称的事件（仅允许当前用户与 SYSTEM 访问）。
    /// 失败行为：名称为空或含内嵌空字符返回 E_INVALIDARG；同名非事件内核对象或权限不足返回对应 HRESULT；永不抛异常。
    [[nodiscard]] static gp::Result<NamedEvent> Create(std::wstring_view name, bool manualReset = false,
                                                       bool initialState = false) noexcept;

    /// 打开已存在的命名事件。
    /// 失败行为：名称为空返回 E_INVALIDARG；事件不存在返回 HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)；
    /// 权限不足或其他系统错误返回对应 HRESULT；永不抛异常。
    [[nodiscard]] static gp::Result<NamedEvent> Open(std::wstring_view name,
                                                     DWORD desiredAccess = SYNCHRONIZE | EVENT_MODIFY_STATE) noexcept;

    /// 将事件置为有信号（Signaled）状态。
    /// 失败行为：句柄无效返回 E_HANDLE，系统调用失败返回对应 HRESULT；永不抛异常。
    HRESULT Set() const noexcept;

    /// 将事件重置为无信号（Nonsignaled）状态。
    /// 失败行为：句柄无效返回 E_HANDLE，系统调用失败返回对应 HRESULT；永不抛异常。
    HRESULT Reset() const noexcept;

    /// 等待事件变为有信号状态，最多等待 timeoutMs 毫秒（默认 INFINITE）。
    /// 失败行为：句柄无效或系统等待出错返回 WaitResult::Failed，超时返回 WaitResult::Timeout；永不抛异常。
    [[nodiscard]] WaitResult Wait(DWORD timeoutMs = INFINITE) const noexcept;

    /// 查询本次 Create 调用时同名事件是否已在内核中存在；永不失败。
    [[nodiscard]] bool AlreadyExisted() const noexcept
    {
        return m_alreadyExisted;
    }

    /// 返回底层事件 HANDLE（无效时为 nullptr）；供传入 WaitAny 或 MsgWaitForMultipleObjectsEx 使用。
    [[nodiscard]] HANDLE Get() const noexcept
    {
        return m_handle.get();
    }

    /// 查询内部句柄是否有效；永不失败。
    [[nodiscard]] bool IsValid() const noexcept
    {
        return m_handle.is_valid();
    }

    /// 关闭事件句柄；幂等、永不失败。
    void Close() noexcept
    {
        m_handle.reset();
        m_alreadyExisted = false;
    }

  private:
    explicit NamedEvent(wil::unique_handle handle, bool alreadyExisted) noexcept
        : m_handle(std::move(handle)), m_alreadyExisted(alreadyExisted)
    {
    }

    wil::unique_handle m_handle;
    bool m_alreadyExisted = false;
};

/// 跨进程命名互斥体（Mutex）RAII 封装：支持单实例检测（AlreadyExisted）与跨进程互斥加锁。
class NamedMutex : private gp::base::core::NonCopyable
{
  public:
    /// 构造空（无效）互斥体对象；永不失败。
    NamedMutex() noexcept = default;

    NamedMutex(NamedMutex&& other) noexcept
        : m_handle(std::move(other.m_handle)), m_alreadyExisted(std::exchange(other.m_alreadyExisted, false))
    {
    }

    NamedMutex& operator=(NamedMutex&& other) noexcept
    {
        if (this != &other)
        {
            Close();
            m_handle = std::move(other.m_handle);
            m_alreadyExisted = std::exchange(other.m_alreadyExisted, false);
        }
        return *this;
    }

    ~NamedMutex() noexcept = default;

    /// 创建或打开命名互斥体（初始不自动占用所有权，即 bInitialOwner = FALSE）。
    /// 若同名互斥体已存在，AlreadyExisted()（及可选输出参数 *alreadyExisted）为 true，可用于进程单实例判定。
    /// 失败行为：名称为空返回 E_INVALIDARG；权限不足或系统错误返回对应 HRESULT；永不抛异常。
    [[nodiscard]] static gp::Result<NamedMutex> Create(std::wstring_view name, bool* alreadyExisted = nullptr) noexcept;

    /// 非阻塞尝试获取互斥体所有权（等价于 0ms 超时的 Lock）。
    /// 注意：当返回 true 时（含正常获取 Signaled 与前任持有进程崩溃遗弃 Abandoned 两种情形），当前线程已持有锁，
    /// 用毕必须调用 Unlock() 释放；返回 false 时未持有锁。永不抛异常。
    [[nodiscard]] bool TryLock() noexcept;

    /// 等待获取互斥体所有权，最多等待 timeoutMs 毫秒（默认 INFINITE）。
    /// 注意：返回 WaitResult::Signaled 或 WaitResult::Abandoned 时当前线程均已获得所有权，用毕必须调用 Unlock()；
    /// 返回 Timeout 或 Failed 时未获得所有权。永不抛异常。
    [[nodiscard]] WaitResult Lock(DWORD timeoutMs = INFINITE) noexcept;

    /// 释放当前线程持有的互斥体所有权。
    /// 失败行为：句柄无效返回 E_HANDLE；当前线程未持有该互斥体返回 HRESULT_FROM_WIN32(ERROR_NOT_OWNER)；永不抛异常。
    HRESULT Unlock() noexcept;

    /// 查询创建时该命名互斥体是否已经存在（用于单实例检测）；永不失败。
    [[nodiscard]] bool AlreadyExisted() const noexcept
    {
        return m_alreadyExisted;
    }

    /// 返回底层互斥体 HANDLE（无效时为 nullptr）；永不失败。
    [[nodiscard]] HANDLE Get() const noexcept
    {
        return m_handle.get();
    }

    /// 查询内部句柄是否有效；永不失败。
    [[nodiscard]] bool IsValid() const noexcept
    {
        return m_handle.is_valid();
    }

    /// 关闭互斥体句柄；幂等、永不失败。
    void Close() noexcept
    {
        m_handle.reset();
        m_alreadyExisted = false;
    }

  private:
    explicit NamedMutex(wil::unique_handle handle, bool alreadyExisted) noexcept
        : m_handle(std::move(handle)), m_alreadyExisted(alreadyExisted)
    {
    }

    wil::unique_handle m_handle;
    bool m_alreadyExisted = false;
};

/// 等待一组内核句柄中的任意一个触发（基于 WaitForMultipleObjects，最多支持 MAXIMUM_WAIT_OBJECTS = 64 个句柄）。
/// 当返回 Signaled 或 Abandoned 且 index 非空时，*index 写入触发句柄在 handles 中的零基下标；
/// 失败行为：handles 为空、数量超过 MAXIMUM_WAIT_OBJECTS、含空/无效句柄或系统调用失败时返回 WaitResult::Failed
/// （此时若 index 非空则置为 MAXDWORD）；超时返回 WaitResult::Timeout；永不抛异常。
[[nodiscard]] WaitResult WaitAny(std::span<const HANDLE> handles, DWORD timeoutMs, DWORD* index = nullptr) noexcept;

} // namespace gp::base::ipc
