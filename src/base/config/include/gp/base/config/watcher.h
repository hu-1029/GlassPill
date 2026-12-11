#pragma once

// 基于 RegNotifyChangeKeyValue 与 Windows 线程池的注册表变更异步合并订阅器。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace gp::base::config
{

/// 注册表子树变更异步订阅器，自动将短时间内的多次写入合并为一次回调通知。
/// 回调在 Windows 线程池线程上触发，调用方如需访问 UI/引擎线程需自行投递；
/// Stop() 保证返回后不再触发任何回调（注意：禁止在 onChanged 回调内部调用 Stop()）。
class ConfigWatcher : private gp::base::core::NonMovable
{
  public:
    ConfigWatcher() noexcept;
    ~ConfigWatcher() noexcept;

    /// 启动对指定注册表根键及子路径（含全部子树）的变更监听；若已在运行则先安全停止旧监听。
    /// coalesceMs 为变更合并窗口（毫秒，默认 50ms）。
    /// 失败行为：root 为空、onChanged 为空返回 E_INVALIDARG；打开/创建键或注册线程池对象失败返回对应 HRESULT；
    /// 永不抛异常。
    [[nodiscard]] HRESULT Start(HKEY root, std::wstring rootPath, std::function<void()> onChanged,
                                uint32_t coalesceMs = 50U) noexcept;

    /// 停止监听并同步等待所有正在执行的线程池回调退出；幂等、永不抛异常，返回后保证不再触发回调。
    void Stop() noexcept;

    /// 查询当前是否处于运行监听状态；永不失败。
    [[nodiscard]] bool IsRunning() const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace gp::base::config
