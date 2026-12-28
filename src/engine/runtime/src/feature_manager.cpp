#include <gp/base/log/log.h>
#include <gp/contracts/settings/general.h>
#include <gp/engine/runtime/feature_manager.h>
#include <gp/engine/runtime/unload_scope.h>
#include <gp/engine/safety/guarded_call.h>

#include <algorithm>
#include <cstdint>
#include <format>
#include <utility>

namespace gp::engine::runtime
{
namespace
{
// 降级只影响能力和健康状态，已生效的修改仍需维护互斥并在停用时撤销。
constexpr bool IsActive(FeatureStatus status) noexcept
{
    return status == FeatureStatus::Running || status == FeatureStatus::Degraded;
}
} // namespace

FeatureManager::FeatureManager(const ServiceRegistry& services, const base::config::ConfigStore& config,
                               base::os::OsInfo osInfo, StatusChangedCallback onStatusChanged)
    : m_services(services), m_config(&config), m_osInfo(std::move(osInfo)),
      m_onStatusChanged(std::move(onStatusChanged))
{
}

FeatureManager::~FeatureManager() noexcept
{
    // 析构阶段先断开外部观察者回调，防止回调已销毁的上层对象，随后逆序停止并逆序销毁实例
    m_onStatusChanged = nullptr;
    StopAll();

    while (!m_entries.empty())
    {
        ManagedFeature tail = std::move(m_entries.back());
        m_entries.pop_back();
        if (tail.instance)
        {
            const std::string destroyTag = "feature.destroy." + tail.id;
            (void)safety::GuardedCall(destroyTag, [&] { tail.instance.reset(); });
        }
    }
}

void FeatureManager::SetStatusChangedCallback(StatusChangedCallback callback)
{
    m_onStatusChanged = std::move(callback);
}

void FeatureManager::Register(std::span<const FeatureRegistration> registrations)
{
    for (const FeatureRegistration& reg : registrations)
    {
        if (!reg.id.empty())
        {
            const auto dup = std::find_if(m_entries.begin(), m_entries.end(),
                                          [&reg](const ManagedFeature& item) { return item.id == reg.id; });
            if (dup != m_entries.end())
            {
                GP_LOG_ERROR("runtime", "duplicate feature registration '{}' ignored", reg.id);
                continue;
            }
        }

        if (reg.create == nullptr)
        {
            if (reg.id.empty())
            {
                GP_LOG_ERROR("runtime", "ignored empty feature registration with null factory");
                continue;
            }

            GP_LOG_ERROR("runtime", "feature '{}' has null factory, isolated as Faulted", reg.id);
            ManagedFeature broken;
            broken.id = std::string(reg.id);
            m_entries.push_back(std::move(broken));
            m_snapshots.push_back(FeatureSnapshot{std::string(reg.id), FeatureStatus::Faulted, E_POINTER});
            continue;
        }

        std::unique_ptr<IFeature> created;
        const std::string createTag =
            reg.id.empty() ? std::string("feature.create.<unnamed>") : std::format("feature.create.{}", reg.id);
        const HRESULT createHr = safety::GuardedCall(createTag, [&] { created = reg.create(); });
        if (FAILED(createHr) || !created)
        {
            const HRESULT faultHr = FAILED(createHr) ? createHr : E_POINTER;
            GP_LOG_ERROR("runtime", "feature '{}' factory failed (hr=0x{:08X}), isolated as Faulted", reg.id,
                         static_cast<uint32_t>(faultHr));
            if (!reg.id.empty())
            {
                ManagedFeature broken;
                broken.id = std::string(reg.id);
                m_entries.push_back(std::move(broken));
                m_snapshots.push_back(FeatureSnapshot{std::string(reg.id), FeatureStatus::Faulted, faultHr});
            }
            continue;
        }

        const FeatureInfo& info = created->Info();
        const std::string_view effectiveId = !info.id.empty() ? info.id : reg.id;
        if (effectiveId.empty())
        {
            GP_LOG_ERROR("runtime", "feature instance returned empty id, ignored");
            continue;
        }

        if (!reg.id.empty() && !info.id.empty() && reg.id != info.id)
        {
            GP_LOG_WARN("runtime", "feature registration id '{}' differs from Info().id '{}', using Info().id", reg.id,
                        info.id);
        }

        const auto dupEffective =
            std::find_if(m_entries.begin(), m_entries.end(),
                         [effectiveId](const ManagedFeature& item) { return item.id == effectiveId; });
        if (dupEffective != m_entries.end())
        {
            GP_LOG_ERROR("runtime", "duplicate feature id '{}' ignored", effectiveId);
            continue;
        }

        const size_t idx = m_entries.size();
        ManagedFeature entry;
        entry.id = std::string(effectiveId);
        entry.startGuardTag = std::format("feature.start.{}", effectiveId);
        entry.stopGuardTag = std::format("feature.stop.{}", effectiveId);
        entry.settingsGuardTag = std::format("feature.settings.{}", effectiveId);
        entry.enabledGuardTag = std::format("feature.enabled.{}", effectiveId);
        entry.minBuild = info.minBuild;
        entry.maxBuild = info.maxBuild;
        for (const std::string_view conflictId : info.conflictsWith)
        {
            if (!conflictId.empty() && conflictId != effectiveId)
            {
                entry.conflictsWith.emplace_back(conflictId);
            }
        }
        auto reporter = [this, idx](FeatureStatus st, HRESULT hr) noexcept { OnFeatureReportedStatus(idx, st, hr); };
        const base::config::ConfigStore& cfg = *m_config;
        entry.context = std::make_unique<FeatureContext>(effectiveId, m_services, cfg, m_osInfo, std::move(reporter));
        entry.instance = std::move(created);

        m_entries.push_back(std::move(entry));
        m_snapshots.push_back(FeatureSnapshot{std::string(effectiveId), FeatureStatus::Disabled, S_OK});
    }
}

void FeatureManager::StartAll() noexcept
{
    const bool globalEnabled = m_config->Get(contracts::settings::general::kEnabled);

    for (size_t i = 0U; i < m_entries.size(); ++i)
    {
        ManagedFeature& entry = m_entries[i];
        if (!entry.instance)
        {
            continue;
        }

        if (!IsBuildSupported(entry))
        {
            if (IsActive(m_snapshots[i].status))
            {
                (void)InvokeStopGuarded(entry);
            }
            UpdateSnapshot(i, FeatureStatus::Unsupported, S_OK);
            GP_LOG_INFO("runtime", "feature '{}' skipped: unsupported build {}", entry.id, m_osInfo.build);
            continue;
        }

        if (m_snapshots[i].status == FeatureStatus::Faulted)
        {
            continue;
        }

        bool enabled = false;
        const HRESULT evalHr = EvaluateEnabled(entry, *m_config, globalEnabled, enabled);
        if (FAILED(evalHr))
        {
            if (IsActive(m_snapshots[i].status))
            {
                (void)InvokeStopGuarded(entry);
            }
            UpdateSnapshot(i, FeatureStatus::Faulted, evalHr);
            continue;
        }

        if (!enabled)
        {
            if (IsActive(m_snapshots[i].status))
            {
                const HRESULT stopHr = InvokeStopGuarded(entry);
                if (FAILED(stopHr))
                {
                    UpdateSnapshot(i, FeatureStatus::Faulted, stopHr);
                    continue;
                }
            }
            UpdateSnapshot(i, FeatureStatus::Disabled, S_OK);
            continue;
        }

        if (HasRunningConflictBefore(i))
        {
            if (IsActive(m_snapshots[i].status))
            {
                const HRESULT stopHr = InvokeStopGuarded(entry);
                if (FAILED(stopHr))
                {
                    UpdateSnapshot(i, FeatureStatus::Faulted, stopHr);
                    continue;
                }
            }
            UpdateSnapshot(i, FeatureStatus::Conflicted, S_OK);
            GP_LOG_INFO("runtime", "feature '{}' skipped: conflicted with higher-priority running feature", entry.id);
            continue;
        }

        if (IsActive(m_snapshots[i].status))
        {
            continue;
        }

        PreemptLowerPriorityConflicts(i);
        StartEntry(i);
    }
}

void FeatureManager::StopAll() noexcept
{
    for (size_t i = m_entries.size(); i-- > 0U;)
    {
        const FeatureStatus current = m_snapshots[i].status;
        if (IsActive(current))
        {
            const HRESULT stopHr = InvokeStopGuarded(m_entries[i]);
            if (FAILED(stopHr))
            {
                UnloadScope::Fail(stopHr);
                UpdateSnapshot(i, FeatureStatus::Faulted, stopHr);
            }
            else
            {
                UpdateSnapshot(i, FeatureStatus::Disabled, S_OK);
                GP_LOG_INFO("runtime", "feature '{}' stopped", m_entries[i].id);
            }
        }
        else if (current == FeatureStatus::Conflicted)
        {
            UpdateSnapshot(i, FeatureStatus::Disabled, S_OK);
        }
    }
}

void FeatureManager::ApplySettings(const base::config::ConfigStore& config) noexcept
{
    m_config = &config;
    for (ManagedFeature& entry : m_entries)
    {
        if (entry.context)
        {
            entry.context->SetConfig(config);
        }
    }

    const size_t count = m_entries.size();
    if (count == 0U)
    {
        return;
    }

    struct EvalResult
    {
        bool eligible = false;
        FeatureStatus targetStatus = FeatureStatus::Disabled;
        HRESULT error = S_OK;
    };

    const bool globalEnabled = config.Get(contracts::settings::general::kEnabled);
    std::vector<EvalResult> evals(count);

    for (size_t i = 0U; i < count; ++i)
    {
        ManagedFeature& entry = m_entries[i];
        if (!entry.instance)
        {
            evals[i] = EvalResult{false, FeatureStatus::Faulted, m_snapshots[i].lastError};
            continue;
        }

        if (!IsBuildSupported(entry))
        {
            evals[i] = EvalResult{false, FeatureStatus::Unsupported, S_OK};
            continue;
        }

        bool enabled = false;
        const HRESULT evalHr = EvaluateEnabled(entry, config, globalEnabled, enabled);
        if (FAILED(evalHr))
        {
            evals[i] = EvalResult{false, FeatureStatus::Faulted, evalHr};
            continue;
        }

        if (!enabled)
        {
            evals[i] = EvalResult{false, FeatureStatus::Disabled, S_OK};
            continue;
        }

        if (m_snapshots[i].status == FeatureStatus::Faulted)
        {
            // 已故障隔离的功能在仍处于启用状态时不自动反复重启；仅当用户先禁用再重新启用时才允许恢复尝试
            evals[i] = EvalResult{false, FeatureStatus::Faulted, m_snapshots[i].lastError};
            continue;
        }

        evals[i] = EvalResult{true, FeatureStatus::Running, S_OK};
    }

    // 第一阶段：按逆序停止所有已不再启用、不再支持或评估异常的运行中功能
    for (size_t i = count; i-- > 0U;)
    {
        if (evals[i].eligible)
        {
            continue;
        }

        if (IsActive(m_snapshots[i].status))
        {
            const HRESULT stopHr = InvokeStopGuarded(m_entries[i]);
            if (evals[i].targetStatus == FeatureStatus::Faulted)
            {
                UpdateSnapshot(i, FeatureStatus::Faulted, evals[i].error);
            }
            else if (FAILED(stopHr))
            {
                UpdateSnapshot(i, FeatureStatus::Faulted, stopHr);
            }
            else
            {
                UpdateSnapshot(i, evals[i].targetStatus, S_OK);
                GP_LOG_INFO("runtime", "feature '{}' stopped by settings update", m_entries[i].id);
            }
        }
        else
        {
            UpdateSnapshot(i, evals[i].targetStatus, evals[i].error);
        }
    }

    // 第二阶段：按注册正序处理所有设置已启用且合格的功能，严格维护先注册者优先不变量
    for (size_t i = 0U; i < count; ++i)
    {
        if (!evals[i].eligible)
        {
            continue;
        }

        if (HasRunningConflictBefore(i))
        {
            if (IsActive(m_snapshots[i].status))
            {
                const HRESULT stopHr = InvokeStopGuarded(m_entries[i]);
                if (FAILED(stopHr))
                {
                    UpdateSnapshot(i, FeatureStatus::Faulted, stopHr);
                    continue;
                }
            }
            UpdateSnapshot(i, FeatureStatus::Conflicted, S_OK);
            continue;
        }

        if (IsActive(m_snapshots[i].status))
        {
            ManagedFeature& entry = m_entries[i];
            IFeature& fn = *entry.instance;
            const HRESULT changeHr = safety::GuardedCall(entry.settingsGuardTag, [&] { fn.OnSettingsChanged(config); });
            // 回调可能先主动上报 Faulted 并完成清理，随后又抛出异常。
            if (FAILED(changeHr) && IsActive(m_snapshots[i].status))
            {
                GP_LOG_ERROR("runtime",
                             "feature '{}' OnSettingsChanged faulted (hr=0x{:08X}), calling Stop() to isolate",
                             entry.id, static_cast<uint32_t>(changeHr));
                (void)InvokeStopGuarded(entry);
                UpdateSnapshot(i, FeatureStatus::Faulted, changeHr);
            }
            continue;
        }

        // 先停止低优先级的互斥运行功能再启动自身，防止两个互斥功能对系统钩子或属性的修改出现时间重叠
        PreemptLowerPriorityConflicts(i);
        StartEntry(i);
    }
}

std::vector<FeatureSnapshot> FeatureManager::Snapshot() const
{
    return m_snapshots;
}

std::optional<FeatureSnapshot> FeatureManager::FindSnapshot(std::string_view id) const
{
    const auto it = std::find_if(m_snapshots.begin(), m_snapshots.end(),
                                 [id](const FeatureSnapshot& item) { return item.id == id; });
    if (it == m_snapshots.end())
    {
        return std::nullopt;
    }
    return *it;
}

bool FeatureManager::HasFaultedFeatures() const noexcept
{
    return std::any_of(m_snapshots.begin(), m_snapshots.end(),
                       [](const FeatureSnapshot& item) { return item.status == FeatureStatus::Faulted; });
}

bool FeatureManager::HasDegradedOrFaultedFeatures() const noexcept
{
    return std::any_of(m_snapshots.begin(), m_snapshots.end(), [](const FeatureSnapshot& item) {
        return item.status == FeatureStatus::Degraded || item.status == FeatureStatus::Faulted;
    });
}

bool FeatureManager::IsBuildSupported(const ManagedFeature& entry) const noexcept
{
    if (entry.minBuild > 0U && m_osInfo.build < entry.minBuild)
    {
        return false;
    }
    if (entry.maxBuild > 0U && m_osInfo.build > entry.maxBuild)
    {
        return false;
    }
    return true;
}

bool FeatureManager::AreConflicting(const ManagedFeature& lhs, const ManagedFeature& rhs) noexcept
{
    const bool lhsDeclaresRhs =
        std::find(lhs.conflictsWith.begin(), lhs.conflictsWith.end(), rhs.id) != lhs.conflictsWith.end();
    if (lhsDeclaresRhs)
    {
        return true;
    }
    return std::find(rhs.conflictsWith.begin(), rhs.conflictsWith.end(), lhs.id) != rhs.conflictsWith.end();
}

bool FeatureManager::HasRunningConflictBefore(size_t index) const noexcept
{
    for (size_t j = 0U; j < index; ++j)
    {
        if (IsActive(m_snapshots[j].status) && AreConflicting(m_entries[index], m_entries[j]))
        {
            return true;
        }
    }
    return false;
}

void FeatureManager::PreemptLowerPriorityConflicts(size_t index) noexcept
{
    for (size_t k = m_entries.size(); k-- > index + 1U;)
    {
        if (IsActive(m_snapshots[k].status) && AreConflicting(m_entries[index], m_entries[k]))
        {
            GP_LOG_INFO("runtime", "preempting lower-priority feature '{}' for higher-priority '{}'", m_entries[k].id,
                        m_entries[index].id);
            const HRESULT stopHr = InvokeStopGuarded(m_entries[k]);
            if (FAILED(stopHr))
            {
                UpdateSnapshot(k, FeatureStatus::Faulted, stopHr);
            }
            else
            {
                UpdateSnapshot(k, FeatureStatus::Conflicted, S_OK);
            }
        }
    }
}

HRESULT FeatureManager::EvaluateEnabled(ManagedFeature& entry, const base::config::ConfigStore& config,
                                        bool globalEnabled, bool& outEnabled) noexcept
{
    outEnabled = false;
    if (!globalEnabled)
    {
        return S_OK;
    }

    IFeature& feature = *entry.instance;
    return safety::GuardedCall(entry.enabledGuardTag, [&] { outEnabled = feature.IsEnabledInSettings(config); });
}

void FeatureManager::StartEntry(size_t index) noexcept
{
    ManagedFeature& entry = m_entries[index];
    if (!entry.instance)
    {
        return;
    }

    entry.inStart = true;
    entry.reportedDuringStart = false;
    entry.reportedStatus = FeatureStatus::Running;
    entry.reportedHr = S_OK;

    UpdateSnapshot(index, FeatureStatus::Starting, S_OK);

    IFeature& feature = *entry.instance;
    FeatureContext& ctx = *entry.context;
    const HRESULT startHr = safety::GuardedCall(entry.startGuardTag, [&] { return feature.Start(ctx); });
    entry.inStart = false;

    if (FAILED(startHr))
    {
        GP_LOG_ERROR("runtime", "feature '{}' Start() failed (hr=0x{:08X}), invoking Stop() cleanup", entry.id,
                     static_cast<uint32_t>(startHr));
        (void)InvokeStopGuarded(entry);
        UpdateSnapshot(index, FeatureStatus::Faulted, startHr);
        return;
    }

    if (entry.reportedDuringStart)
    {
        if (entry.reportedStatus == FeatureStatus::Faulted)
        {
            const HRESULT faultHr = FAILED(entry.reportedHr) ? entry.reportedHr : E_FAIL;
            GP_LOG_ERROR("runtime", "feature '{}' reported Faulted during Start() (hr=0x{:08X}), invoking Stop()",
                         entry.id, static_cast<uint32_t>(faultHr));
            (void)InvokeStopGuarded(entry);
            UpdateSnapshot(index, FeatureStatus::Faulted, faultHr);
            return;
        }

        const FeatureStatus finalStatus =
            (entry.reportedStatus == FeatureStatus::Starting) ? FeatureStatus::Running : entry.reportedStatus;
        const HRESULT finalHr = (entry.reportedHr != S_OK) ? entry.reportedHr : startHr;
        UpdateSnapshot(index, finalStatus, finalHr);
        GP_LOG_INFO("runtime", "feature '{}' started with reported status (hr=0x{:08X})", entry.id,
                    static_cast<uint32_t>(finalHr));
        return;
    }

    UpdateSnapshot(index, FeatureStatus::Running, startHr);
    GP_LOG_INFO("runtime", "feature '{}' started", entry.id);
}

HRESULT FeatureManager::InvokeStopGuarded(ManagedFeature& entry) noexcept
{
    if (!entry.instance)
    {
        return S_OK;
    }

    entry.inStop = true;
    const HRESULT stopHr = safety::GuardedCall(entry.stopGuardTag, [&] { entry.instance->Stop(); });
    entry.inStop = false;
    if (FAILED(stopHr))
    {
        GP_LOG_ERROR("runtime", "feature '{}' Stop() faulted (hr=0x{:08X})", entry.id, static_cast<uint32_t>(stopHr));
    }
    return stopHr;
}

void FeatureManager::UpdateSnapshot(size_t index, FeatureStatus status, HRESULT lastError) noexcept
{
    FeatureSnapshot& snap = m_snapshots[index];
    if (snap.status == status && snap.lastError == lastError)
    {
        return;
    }

    snap.status = status;
    snap.lastError = lastError;
    NotifyStatusChanged();
}

void FeatureManager::OnFeatureReportedStatus(size_t index, FeatureStatus status, HRESULT hr) noexcept
{
    if (index >= m_entries.size())
    {
        return;
    }

    ManagedFeature& entry = m_entries[index];
    // Stop 本身也可能上报故障，避免递归清理或覆盖触发隔离的原始错误。
    if (entry.inStop)
    {
        return;
    }
    if (entry.inStart)
    {
        entry.reportedDuringStart = true;
        entry.reportedStatus = status;
        entry.reportedHr = hr;
        return;
    }

    if (!IsActive(m_snapshots[index].status))
    {
        GP_LOG_WARN("runtime", "ignored status report from inactive feature '{}'", entry.id);
        return;
    }

    if (status == FeatureStatus::Faulted)
    {
        (void)InvokeStopGuarded(entry);
        hr = FAILED(hr) ? hr : E_FAIL;
    }
    UpdateSnapshot(index, status, hr);
}

void FeatureManager::NotifyStatusChanged() noexcept
{
    if (!m_onStatusChanged)
    {
        return;
    }

    try
    {
        m_onStatusChanged(std::span<const FeatureSnapshot>(m_snapshots));
    }
    catch (...)
    {
        GP_LOG_ERROR("runtime", "status changed callback threw an unexpected exception");
    }
}

} // namespace gp::engine::runtime
