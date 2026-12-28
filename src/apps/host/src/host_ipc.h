#pragma once

// 宿主侧跨进程命令下发辅助：按 contracts/ipc SeqLock 协议向引擎发布 HostCommand 并触发命名事件。

#include <gp/base/core/win32.h>
#include <gp/base/ipc/named_objects.h>
#include <gp/base/ipc/shared_memory.h>
#include <gp/contracts/ipc/shared_state.h>

#include <string_view>

namespace gp::apps::host
{

/// 反注册时常驻宿主已退出。仅操作已存在的引擎，并等待本次卸载的最终确认。
[[nodiscard]] HRESULT UnloadCurrentEngine(std::wstring_view sharedStateName = {},
                                          std::wstring_view commandEventName = {}, DWORD timeoutMs = 5000) noexcept;

/// 安装维护时先等 StopAllFeatures 的独立回执，再请求最终卸载，防止单槽命令相互覆盖。
[[nodiscard]] HRESULT StopAndUnloadEngine(std::wstring_view sharedStateName = {},
                                          std::wstring_view commandEventName = {}, DWORD timeoutMs = 5000,
                                          bool upgrade = false) noexcept;

// 在宿主主线程抓取命令前的共享状态；后台等待只读取回执，绝不抢占状态事件。
struct DiagnosticRequest
{
    base::ipc::SharedSection<contracts::ipc::SharedStateV1> mapping;
    contracts::ipc::HostSection host{};
    contracts::ipc::EngineSection engine{};
    bool available = false;
    uint64_t sequence = 0;
    ULONGLONG started = 0;

    void Begin(std::wstring_view sharedStateName = {}, std::wstring_view commandEventName = {}) noexcept;
    [[nodiscard]] HRESULT Wait(DWORD timeoutMs = 2000) noexcept;
};

/// 常驻宿主持有映射直到退出。只读引擎段，使用与命令相同的序列号发布在线状态。
class HostIpc : private gp::base::core::NonMovable
{
  public:
    HostIpc() noexcept = default;
    ~HostIpc() noexcept;

    [[nodiscard]] HRESULT Open(std::wstring_view sharedStateName = {}, std::wstring_view statusEventName = {}) noexcept;
    [[nodiscard]] HANDLE StatusEvent() const noexcept
    {
        return m_status.Get();
    }
    [[nodiscard]] bool ReadEngine(gp::contracts::ipc::EngineSection& snapshot) noexcept;
    /// 更新共享状态中的冲突软件检测位掩码（通过 SeqLock 原子发布，不触发命令事件）。
    void PublishConflicts(uint32_t conflictFlags) noexcept;

  private:
    gp::base::ipc::SharedSection<gp::contracts::ipc::SharedStateV1> m_state;
    gp::base::ipc::NamedEvent m_status;
    uint32_t m_conflictFlags = gp::contracts::ipc::kConflictNone;
};

/// 向引擎发送一条控制命令（写共享状态 HostSection 并触发 kEngineCommandEvent）。
/// 一次性命令将 resident 设为 false，以免引擎把即将退出的进程误认为常驻宿主。
/// 可传入自定义对象名以支持单元测试隔离；默认使用 contracts/ids 中的正式跨进程名称。
/// 失败行为：共享内存版本不兼容或系统调用失败返回对应 HRESULT；永不抛异常。
[[nodiscard]] HRESULT SendHostCommand(gp::contracts::ipc::HostCommand command, std::wstring_view sharedStateName = {},
                                      std::wstring_view commandEventName = {}, bool resident = true) noexcept;

} // namespace gp::apps::host
