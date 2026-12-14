#pragma once

// 功能管理器 FeatureManager：集中负责功能注册、Build 门槛检查、互斥裁决、GuardedCall 故障隔离、
// 顺序启动与逆序停止、设置热更新分发以及运行状态快照通知。

#include <gp/base/config/config_store.h>
#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>
#include <gp/base/os/os_info.h>
#include <gp/engine/runtime/feature.h>
#include <gp/engine/runtime/feature_context.h>
#include <gp/engine/runtime/service_registry.h>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace gp::engine::runtime
{

/// 单个功能模块的运行期状态快照（供写入跨进程共享内存及诊断查询）。
struct FeatureSnapshot
{
    std::string id;
    FeatureStatus status = FeatureStatus::Disabled;
    HRESULT lastError = S_OK;
};

/// 功能模块生命周期与状态机管理器（所有方法应在引擎工作线程或测试线程上串行调用）。
class FeatureManager final : private base::core::NonMovable
{
  public:
    /// 状态变化通知回调：每当任意功能的状态或 lastError 发生变化时触发，传入当前全部功能的最新快照视图。
    using StatusChangedCallback = std::function<void(std::span<const FeatureSnapshot>)>;

    /// 构造功能管理器；services 与 config 的生命周期须覆盖本管理器（或直至下次 ApplySettings 替换 config 引用）。
    FeatureManager(const ServiceRegistry& services, const base::config::ConfigStore& config, base::os::OsInfo osInfo,
                   StatusChangedCallback onStatusChanged = {});

    FeatureManager(const ServiceRegistry&&, const base::config::ConfigStore&, base::os::OsInfo,
                   StatusChangedCallback = {}) = delete;
    FeatureManager(const ServiceRegistry&, const base::config::ConfigStore&&, base::os::OsInfo,
                   StatusChangedCallback = {}) = delete;

    /// 析构时逆序停止活跃功能（Running 和 Degraded），再按注册逆序销毁功能实例。
    ~FeatureManager() noexcept;

    /// 设置或替换状态变化通知回调（供运行时连接共享状态同步器）。
    void SetStatusChangedCallback(StatusChangedCallback callback);

    /// 按给定顺序批量实例化并登记功能模块；初始状态均为 Disabled（若工厂函数抛异常或返回空指针则直接隔离为 Faulted）。
    void Register(std::span<const FeatureRegistration> registrations);

    /// 按注册顺序评估并启动所有符合条件的功能：
    /// - Build 不满足 [minBuild, maxBuild] -> Unsupported；
    /// - 全局开关或功能设置未启用 -> Disabled；
    /// - 与已活跃的先注册功能互斥 -> Conflicted；
    /// - 每个 Start 均由 GuardedCall 包裹，失败或崩溃时调用其 Stop 清理并标记为 Faulted，不影响其余功能继续启动。
    void StartAll() noexcept;

    /// 按注册逆序停止所有活跃功能（每个 Stop 均由 GuardedCall 包裹），并将其状态置回 Disabled。
    void StopAll() noexcept;

    /// 应用最新设置存储：
    /// - 比较各功能「设置是否启用」与当前状态，按需停止（逆序）或启动（正序），严格维护「冲突时先注册者优先」不变量；
    /// - 对继续活跃的功能在 GuardedCall 保护下调用 OnSettingsChanged。
    void ApplySettings(const base::config::ConfigStore& config) noexcept;

    /// 获取全部已注册功能当前的状态快照副本（顺序与注册顺序一致）。
    [[nodiscard]] std::vector<FeatureSnapshot> Snapshot() const;

    /// 按功能 ID 查找单个功能的当前状态快照；未注册时返回 std::nullopt。
    [[nodiscard]] std::optional<FeatureSnapshot> FindSnapshot(std::string_view id) const;

    /// 只统计已隔离的故障功能。
    [[nodiscard]] bool HasFaultedFeatures() const noexcept;

    /// 运行时整体健康状态同时反映降级运行和已隔离的故障。
    [[nodiscard]] bool HasDegradedOrFaultedFeatures() const noexcept;

    /// 返回当前已登记的功能总数；永不失败。
    [[nodiscard]] size_t Count() const noexcept
    {
        return m_entries.size();
    }

  private:
    struct ManagedFeature
    {
        std::string id;
        std::string startGuardTag;
        std::string stopGuardTag;
        std::string settingsGuardTag;
        std::string enabledGuardTag;
        std::vector<std::string> conflictsWith;
        uint32_t minBuild = 0U;
        uint32_t maxBuild = 0U;
        std::unique_ptr<FeatureContext> context;
        std::unique_ptr<IFeature> instance;
        bool inStart = false;
        bool inStop = false;
        bool reportedDuringStart = false;
        FeatureStatus reportedStatus = FeatureStatus::Running;
        HRESULT reportedHr = S_OK;
    };

    [[nodiscard]] bool IsBuildSupported(const ManagedFeature& entry) const noexcept;
    [[nodiscard]] static bool AreConflicting(const ManagedFeature& lhs, const ManagedFeature& rhs) noexcept;
    [[nodiscard]] bool HasRunningConflictBefore(size_t index) const noexcept;
    void PreemptLowerPriorityConflicts(size_t index) noexcept;

    [[nodiscard]] HRESULT EvaluateEnabled(ManagedFeature& entry, const base::config::ConfigStore& config,
                                          bool globalEnabled, bool& outEnabled) noexcept;
    void StartEntry(size_t index) noexcept;
    [[nodiscard]] HRESULT InvokeStopGuarded(ManagedFeature& entry) noexcept;

    void UpdateSnapshot(size_t index, FeatureStatus status, HRESULT lastError) noexcept;
    void OnFeatureReportedStatus(size_t index, FeatureStatus status, HRESULT hr) noexcept;
    void NotifyStatusChanged() noexcept;

    const ServiceRegistry& m_services;
    const base::config::ConfigStore* m_config;
    base::os::OsInfo m_osInfo;
    StatusChangedCallback m_onStatusChanged;
    std::vector<ManagedFeature> m_entries;
    std::vector<FeatureSnapshot> m_snapshots;
};

} // namespace gp::engine::runtime
