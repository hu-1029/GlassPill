#pragma once

// 动态封装 ntdll!LdrRegisterDllNotification 以监听进程内延迟加载的模块。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>

#include <string_view>

namespace gp::engine::symbols::detail
{

/// RAII 封装的进程内 DLL 加载通知订阅器。
/// 警告：底层通知回调在操作系统 PEB Loader Lock 持有期间触发，回调实现必须仅做纯内存入队并立即返回，
/// 严禁执行文件 I/O、调用 Win32 模块加载 API 或等待外部重锁。
class DllLoadNotification final : private base::core::NonMovable
{
  public:
    using Callback = void (*)(void* context, std::wstring_view baseDllName, std::wstring_view fullDllName) noexcept;

    DllLoadNotification() noexcept = default;
    ~DllLoadNotification() noexcept;

    /// 向 ntdll 注册模块加载通知；已注册时直接返回 S_OK。
    HRESULT Register(Callback callback, void* context) noexcept;

    /// 注销模块加载通知并等待正在执行的通知回调返回；幂等、永不抛异常。
    void Unregister() noexcept;

  private:
    void* m_cookie = nullptr;
    void* m_unregisterFn = nullptr;
    Callback m_callback = nullptr;
    void* m_context = nullptr;
};

} // namespace gp::engine::symbols::detail
