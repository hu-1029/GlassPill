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
    contracts::settings::TaskbarShape shape = contracts::settings::TaskbarShape::FullWidth;
    bool expandToFullOnMaximize = true;
    uint32_t capsuleCornerRadius = 24U;
    uint32_t capsuleFloatMargin = 4U;
    uint32_t capsuleHorizontalPadding = 12U;
    base::config::Color capsuleBorderColor = base::config::ColorFromArgb(0x33FFFFFFU);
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

    /// 「标准椭圆胶囊」一键预设圆角值（DIP）。
    static constexpr uint32_t kStandardPillCornerRadius = 24U;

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

    /// 选中任意一种椭圆胶囊形态时展开胶囊细节设置，标准全宽模式下折叠隐藏。
    [[nodiscard]] bool IsCapsuleDetailsVisible() const noexcept;

    /// 判断材质效果是否支持自定义色调颜色（仅纯色、亚克力、模糊时可用）。
    [[nodiscard]] static bool EffectUsesColor(contracts::settings::TaskbarEffect effect) noexcept;

    /// 判断指定状态的颜色选择器当前是否应启用。
    [[nodiscard]] bool IsStateColorEnabled(contracts::settings::TaskbarState state) const noexcept;

    /// 构造与当前形态、桌面材质与胶囊参数一致的 EffectPreview 外观描述。
    [[nodiscard]] ui::framework::PreviewAppearance BuildPreviewAppearance() const noexcept;

    // -----------------------------------------------------------------------
    // 离散设置写入（立即落盘并 BumpRevision）
    // -----------------------------------------------------------------------

    HRESULT SetEnabled(bool enabled) noexcept;
    HRESULT SetShape(contracts::settings::TaskbarShape shape) noexcept;
    HRESULT SetExpandToFullOnMaximize(bool expand) noexcept;
    HRESULT ApplyStandardPillPreset() noexcept;
    HRESULT SetStateOverride(contracts::settings::TaskbarState state, bool overrideEnabled) noexcept;
    HRESULT SetStateEffect(contracts::settings::TaskbarState state, contracts::settings::TaskbarEffect effect) noexcept;
    HRESULT SetHideBorder(bool hideBorder) noexcept;
    HRESULT SetApplyToSecondary(bool apply) noexcept;

    // -----------------------------------------------------------------------
    // 连续拖动设置写入（50ms 节流，支持松开立即 Flush）
    // -----------------------------------------------------------------------

    bool SetCapsuleCornerRadius(uint32_t radius, TimePoint now = Clock::now()) noexcept;
    bool SetCapsuleFloatMargin(uint32_t margin, TimePoint now = Clock::now()) noexcept;
    bool SetCapsuleHorizontalPadding(uint32_t padding, TimePoint now = Clock::now()) noexcept;
    bool SetCapsuleBorderColor(base::config::Color color, TimePoint now = Clock::now()) noexcept;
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
        kDirtyCornerRadius = 1U << 0U,
        kDirtyFloatMargin = 1U << 1U,
        kDirtyHorizontalPadding = 1U << 2U,
        kDirtyBorderColor = 1U << 3U,
        kDirtyTransitionMs = 1U << 4U,
        kDirtyStateColorBase = 1U << 8U,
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
