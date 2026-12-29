#pragma once

// 透明任务栏设置页无界面视图模型：负责「ConfigStore 设置 ↔ 控件状态」双向映射、
// 动态预览参数推导、50ms 连续拖动写入节流与一键恢复默认。

#include <gp/base/config/config_store.h>
#include <gp/base/config/value.h>
#include <gp/contracts/settings/taskbar_transparency.h>
#include <gp/ui/framework/controls/effect_preview.h>

#include "write_throttler.h"

#include <array>
#include <chrono>
#include <cstdint>

namespace gp::apps::settings
{

struct StateAppearanceVm
{
    bool overrideEnabled = false;
    contracts::settings::TaskbarEffect effect = contracts::settings::TaskbarEffect::SystemDefault;
    base::config::Color color{};

    bool operator==(const StateAppearanceVm&) const noexcept = default;
};

struct TaskbarTransparencyState
{
    bool enabled = true;
    std::array<StateAppearanceVm, contracts::settings::kTaskbarStateCount> states{};
    bool hideBorder = true;
    bool applyToSecondary = true;
    uint32_t transitionMs = 167U;

    bool operator==(const TaskbarTransparencyState&) const noexcept = default;
};

class TaskbarTransparencyViewModel
{
  public:
    using Clock = WriteThrottler::Clock;
    using TimePoint = WriteThrottler::TimePoint;

    /// 默认拖动节流间隔（50ms，与引擎侧 ConfigWatcher 合并窗口对齐）。
    static constexpr std::chrono::milliseconds kDefaultThrottleInterval{50};

    explicit TaskbarTransparencyViewModel(base::config::ConfigStore* store,
                                          std::chrono::milliseconds throttleInterval = kDefaultThrottleInterval);

    /// 从 ConfigStore 读取全部透明任务栏设置项并更新当前状态。
    void LoadFromStore() noexcept;

    /// 响应外部配置变更通知：若当前没有拖动中的未落盘写入且存储内容发生变化，则更新状态并返回 true。
    [[nodiscard]] bool ReloadIfExternalChange() noexcept;

    /// 返回当前只读视图状态快照。
    [[nodiscard]] const TaskbarTransparencyState& State() const noexcept
    {
        return m_state;
    }

    // -----------------------------------------------------------------------
    // 控件派生状态查询（纯逻辑）
    // -----------------------------------------------------------------------

    /// 纯色和亚克力支持自定义色调。
    [[nodiscard]] static bool EffectUsesColor(contracts::settings::TaskbarEffect effect) noexcept;

    /// 判断指定状态的颜色选择器当前是否应启用。
    [[nodiscard]] bool IsStateColorEnabled(contracts::settings::TaskbarState state) const noexcept;

    /// 根据桌面材质构造预览。
    [[nodiscard]] ui::framework::PreviewAppearance BuildPreviewAppearance() const noexcept;

    // -----------------------------------------------------------------------
    // 离散设置写入（立即落盘并 BumpRevision）
    // -----------------------------------------------------------------------

    HRESULT SetEnabled(bool enabled) noexcept;
    HRESULT SetStateOverride(contracts::settings::TaskbarState state, bool overrideEnabled) noexcept;
    HRESULT SetStateEffect(contracts::settings::TaskbarState state, contracts::settings::TaskbarEffect effect) noexcept;
    HRESULT SetHideBorder(bool hideBorder) noexcept;
    HRESULT SetApplyToSecondary(bool apply) noexcept;

    // -----------------------------------------------------------------------
    // 连续拖动设置写入（50ms 节流，支持松开立即 Flush）
    // -----------------------------------------------------------------------

    bool SetStateColor(contracts::settings::TaskbarState state, base::config::Color color,
                       TimePoint now = Clock::now()) noexcept;
    bool SetTransitionMs(uint32_t transitionMs, TimePoint now = Clock::now()) noexcept;

    bool FlushPendingWrites(TimePoint now = Clock::now()) noexcept;
    bool TickThrottler(TimePoint now = Clock::now()) noexcept;
    [[nodiscard]] bool HasPendingWrites() const noexcept
    {
        return m_throttler.HasPending();
    }

    /// 对本功能全部设置项调用 ConfigStore::Reset、递增 Revision 并重新加载默认值。
    HRESULT ResetAllDefaults() noexcept;

  private:
    enum DirtyBit : uint32_t
    {
        kDirtyNone = 0U,
        kDirtyTransitionMs = 1U,
        kDirtyStateColorBase = 1U << 1U,
    };

    static constexpr uint32_t DirtyBitForStateColor(contracts::settings::TaskbarState state) noexcept
    {
        return kDirtyStateColorBase << static_cast<uint32_t>(state);
    }

    [[nodiscard]] TaskbarTransparencyState ReadStateFromStore() const noexcept;
    void CommitDirtyFields() noexcept;

    base::config::ConfigStore* m_store = nullptr;
    TaskbarTransparencyState m_state{};
    uint32_t m_dirtyMask = kDirtyNone;
    WriteThrottler m_throttler;
};

} // namespace gp::apps::settings
