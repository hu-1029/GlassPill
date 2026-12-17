#pragma once

// 共享状态只读读取器与诊断文本格式化工具（严格只以 FILE_MAP_READ 打开，不写入共享内存）。

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>
#include <gp/base/os/os_info.h>
#include <gp/contracts/ipc/shared_state.h>

#include <wil/resource.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gp::apps::settings
{

struct SharedStateSnapshot
{
    bool available = false;
    contracts::ipc::HostSection host{};
    contracts::ipc::EngineSection engine{};
};

/// 只读访问宿主与引擎共享状态 V1 的轻量封装，内部按 SeqLock 协议执行无锁一致性读取。
class SharedStateReader : private base::core::NonCopyable
{
  public:
    SharedStateReader() noexcept = default;
    ~SharedStateReader() noexcept = default;

    /// 尝试以只读权限打开已存在的共享状态映射并校验头部；若尚未创建则返回 false（不创建新映射）。
    [[nodiscard]] bool TryOpen(std::wstring_view sharedStateName) noexcept;

    /// 关闭当前映射句柄。
    void Close() noexcept;

    /// 是否已打开有效只读映射。
    [[nodiscard]] bool IsOpen() const noexcept
    {
        return m_view != nullptr;
    }

    /// 读取一份一致的共享状态快照；若尚未打开则自动尝试以 sharedStateName 只读打开一次。
    [[nodiscard]] SharedStateSnapshot ReadSnapshot(std::wstring_view sharedStateName) noexcept;

  private:
    [[nodiscard]] bool ReadEngineLocked(contracts::ipc::EngineSection& out) const noexcept;
    [[nodiscard]] bool ReadHostLocked(contracts::ipc::HostSection& out) const noexcept;

    wil::unique_handle m_mapping;
    wil::unique_mapview_ptr<const void> m_view;
};

[[nodiscard]] std::wstring FormatEngineStatus(contracts::ipc::EngineStatus status);
[[nodiscard]] std::wstring FormatSafeModeReason(contracts::ipc::SafeModeReason reason);
[[nodiscard]] std::wstring FormatLoadPath(uint32_t loadPath, bool engineLoaded);
[[nodiscard]] std::wstring FormatFeatureStatus(contracts::ipc::FeatureStatus status);
[[nodiscard]] std::wstring FormatVersionQuad(const uint32_t (&version)[4]);
[[nodiscard]] std::vector<std::wstring> DecodeConflictNames(uint32_t conflictFlags);
[[nodiscard]] std::wstring FormatConflictSummary(uint32_t conflictFlags);
[[nodiscard]] std::wstring FormatSystemVersion(const base::os::OsInfo& info);
[[nodiscard]] std::wstring FormatDiagnosticsReport(const SharedStateSnapshot& snapshot, const base::os::OsInfo* osInfo);

} // namespace gp::apps::settings
