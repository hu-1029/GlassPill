#include "taskbar_transparency_vm.h"

#include <cstddef>

namespace gp::apps::settings
{

namespace
{

namespace tt = contracts::settings::taskbar_transparency;
using contracts::settings::kTaskbarStateCount;
using contracts::settings::TaskbarEffect;
using contracts::settings::TaskbarShape;
using contracts::settings::TaskbarState;
using ui::framework::PreviewAppearance;
using ui::framework::PreviewEffect;
using ui::framework::PreviewShape;

[[nodiscard]] size_t StateIndex(TaskbarState state) noexcept
{
    const auto idx = static_cast<size_t>(state);
    return (idx < kTaskbarStateCount) ? idx : 0U;
}

[[nodiscard]] PreviewShape ToPreviewShape(TaskbarShape shape) noexcept
{
    switch (shape)
    {
    case TaskbarShape::CapsuleDock:
        return PreviewShape::CapsuleDock;
    case TaskbarShape::SegmentedCapsule:
        return PreviewShape::SegmentedCapsule;
    case TaskbarShape::FullWidth:
    default:
        return PreviewShape::FullWidth;
    }
}

} // namespace

TaskbarTransparencyViewModel::TaskbarTransparencyViewModel(base::config::ConfigStore* store,
                                                           std::chrono::milliseconds throttleInterval)
    : m_store(store), m_throttler(throttleInterval, [this]() noexcept { CommitDirtyFields(); })
{
    LoadFromStore();
}

TaskbarTransparencyState TaskbarTransparencyViewModel::ReadStateFromStore() const noexcept
{
    TaskbarTransparencyState out;
    if (m_store == nullptr)
    {
        out.states[0].overrideEnabled = true;
        out.states[0].effect = tt::kDesktopEffect.defaultValue;
        out.states[0].color = tt::kDesktopColor.defaultValue;
        for (size_t i = 1U; i < kTaskbarStateCount; ++i)
        {
            const auto st = static_cast<TaskbarState>(i);
            out.states[i].overrideEnabled = tt::OverrideSetting(st).defaultValue;
            out.states[i].effect = tt::EffectSetting(st).defaultValue;
            out.states[i].color = tt::ColorSetting(st).defaultValue;
        }
        return out;
    }

    out.enabled = m_store->Get(tt::kEnabled);
    out.shape = m_store->Get(tt::kShape);
    out.expandToFullOnMaximize = m_store->Get(tt::kExpandToFullOnMaximize);
    out.capsuleCornerRadius = m_store->Get(tt::kCapsuleCornerRadius);
    out.capsuleFloatMargin = m_store->Get(tt::kCapsuleFloatMargin);
    out.capsuleHorizontalPadding = m_store->Get(tt::kCapsuleHorizontalPadding);
    out.capsuleBorderColor = m_store->Get(tt::kCapsuleBorderColor);

    for (size_t i = 0U; i < kTaskbarStateCount; ++i)
    {
        const auto st = static_cast<TaskbarState>(i);
        out.states[i].overrideEnabled = (i == 0U) ? true : m_store->Get(tt::OverrideSetting(st));
        out.states[i].effect = m_store->Get(tt::EffectSetting(st));
        out.states[i].color = m_store->Get(tt::ColorSetting(st));
    }

    out.hideBorder = m_store->Get(tt::kHideBorder);
    out.applyToSecondary = m_store->Get(tt::kApplyToSecondary);
    out.transitionMs = m_store->Get(tt::kTransitionMs);
    return out;
}

void TaskbarTransparencyViewModel::LoadFromStore() noexcept
{
    m_throttler.CancelPending();
    m_dirtyMask = kDirtyNone;
    m_state = ReadStateFromStore();
}

bool TaskbarTransparencyViewModel::ReloadIfExternalChange() noexcept
{
    if (m_store == nullptr || m_throttler.HasPending() || m_dirtyMask != kDirtyNone)
    {
        return false;
    }

    const TaskbarTransparencyState latest = ReadStateFromStore();
    if (latest == m_state)
    {
        return false;
    }

    m_state = latest;
    return true;
}

bool TaskbarTransparencyViewModel::IsCapsuleDetailsVisible() const noexcept
{
    return m_state.shape != TaskbarShape::FullWidth;
}

bool TaskbarTransparencyViewModel::EffectUsesColor(TaskbarEffect effect) noexcept
{
    return effect == TaskbarEffect::SolidColor || effect == TaskbarEffect::Acrylic || effect == TaskbarEffect::Blur;
}

bool TaskbarTransparencyViewModel::IsStateColorEnabled(TaskbarState state) const noexcept
{
    const auto& entry = m_state.states[StateIndex(state)];
    if (state != TaskbarState::Desktop && !entry.overrideEnabled)
    {
        return false;
    }
    return EffectUsesColor(entry.effect);
}

PreviewAppearance TaskbarTransparencyViewModel::BuildPreviewAppearance() const noexcept
{
    PreviewAppearance appearance;
    appearance.shape = m_state.enabled ? ToPreviewShape(m_state.shape) : PreviewShape::FullWidth;
    appearance.cornerRadius = static_cast<float>(m_state.capsuleCornerRadius);
    appearance.floatMargin = static_cast<float>(m_state.capsuleFloatMargin);
    appearance.borderColor = m_state.capsuleBorderColor;
    appearance.hideBorder = m_state.enabled ? m_state.hideBorder : false;

    if (!m_state.enabled)
    {
        appearance.effect = PreviewEffect::Acrylic;
        appearance.tint = base::config::ColorFromArgb(0xC8202020U);
        return appearance;
    }

    const auto& desktop = m_state.states[StateIndex(TaskbarState::Desktop)];
    switch (desktop.effect)
    {
    case TaskbarEffect::SystemDefault:
        appearance.effect = PreviewEffect::Acrylic;
        appearance.tint = base::config::ColorFromArgb(0xC8202020U);
        break;
    case TaskbarEffect::Transparent:
        appearance.effect = PreviewEffect::Transparent;
        appearance.tint = {};
        break;
    case TaskbarEffect::SolidColor:
        appearance.effect = PreviewEffect::Solid;
        appearance.tint = desktop.color;
        break;
    case TaskbarEffect::Acrylic:
    case TaskbarEffect::Blur:
    default:
        appearance.effect = PreviewEffect::Acrylic;
        appearance.tint = desktop.color;
        break;
    }
    return appearance;
}

HRESULT TaskbarTransparencyViewModel::SetEnabled(bool enabled) noexcept
{
    m_state.enabled = enabled;
    if (m_store == nullptr)
    {
        return S_OK;
    }
    const HRESULT hr = m_store->Set(tt::kEnabled, enabled);
    if (FAILED(hr))
    {
        return hr;
    }
    return m_store->BumpRevision();
}

HRESULT TaskbarTransparencyViewModel::SetShape(TaskbarShape shape) noexcept
{
    if (!contracts::settings::IsValidTaskbarShape(shape))
    {
        return E_INVALIDARG;
    }
    m_state.shape = shape;
    if (m_store == nullptr)
    {
        return S_OK;
    }
    const HRESULT hr = m_store->Set(tt::kShape, shape);
    if (FAILED(hr))
    {
        return hr;
    }
    return m_store->BumpRevision();
}

HRESULT TaskbarTransparencyViewModel::SetExpandToFullOnMaximize(bool expand) noexcept
{
    m_state.expandToFullOnMaximize = expand;
    if (m_store == nullptr)
    {
        return S_OK;
    }
    const HRESULT hr = m_store->Set(tt::kExpandToFullOnMaximize, expand);
    if (FAILED(hr))
    {
        return hr;
    }
    return m_store->BumpRevision();
}

HRESULT TaskbarTransparencyViewModel::ApplyStandardPillPreset() noexcept
{
    m_state.capsuleCornerRadius = tt::ClampCapsuleCornerRadius(kStandardPillCornerRadius);
    m_dirtyMask &= ~kDirtyCornerRadius;
    if (m_store == nullptr)
    {
        return S_OK;
    }
    const HRESULT hr = m_store->Set(tt::kCapsuleCornerRadius, m_state.capsuleCornerRadius);
    if (FAILED(hr))
    {
        return hr;
    }
    return m_store->BumpRevision();
}

HRESULT TaskbarTransparencyViewModel::SetStateOverride(TaskbarState state, bool overrideEnabled) noexcept
{
    if (!contracts::settings::IsValidTaskbarState(state) || state == TaskbarState::Desktop)
    {
        return E_INVALIDARG;
    }
    m_state.states[StateIndex(state)].overrideEnabled = overrideEnabled;
    if (m_store == nullptr)
    {
        return S_OK;
    }
    const HRESULT hr = m_store->Set(tt::OverrideSetting(state), overrideEnabled);
    if (FAILED(hr))
    {
        return hr;
    }
    return m_store->BumpRevision();
}

HRESULT TaskbarTransparencyViewModel::SetStateEffect(TaskbarState state, TaskbarEffect effect) noexcept
{
    if (!contracts::settings::IsValidTaskbarState(state) || !contracts::settings::IsValidTaskbarEffect(effect))
    {
        return E_INVALIDARG;
    }
    m_state.states[StateIndex(state)].effect = effect;
    if (m_store == nullptr)
    {
        return S_OK;
    }
    const HRESULT hr = m_store->Set(tt::EffectSetting(state), effect);
    if (FAILED(hr))
    {
        return hr;
    }
    return m_store->BumpRevision();
}

HRESULT TaskbarTransparencyViewModel::SetHideBorder(bool hideBorder) noexcept
{
    m_state.hideBorder = hideBorder;
    if (m_store == nullptr)
    {
        return S_OK;
    }
    const HRESULT hr = m_store->Set(tt::kHideBorder, hideBorder);
    if (FAILED(hr))
    {
        return hr;
    }
    return m_store->BumpRevision();
}

HRESULT TaskbarTransparencyViewModel::SetApplyToSecondary(bool apply) noexcept
{
    m_state.applyToSecondary = apply;
    if (m_store == nullptr)
    {
        return S_OK;
    }
    const HRESULT hr = m_store->Set(tt::kApplyToSecondary, apply);
    if (FAILED(hr))
    {
        return hr;
    }
    return m_store->BumpRevision();
}

bool TaskbarTransparencyViewModel::SetCapsuleCornerRadius(uint32_t radius, TimePoint now) noexcept
{
    m_state.capsuleCornerRadius = tt::ClampCapsuleCornerRadius(radius);
    m_dirtyMask |= kDirtyCornerRadius;
    return m_throttler.Trigger(now);
}

bool TaskbarTransparencyViewModel::SetCapsuleFloatMargin(uint32_t margin, TimePoint now) noexcept
{
    m_state.capsuleFloatMargin = tt::ClampCapsuleFloatMargin(margin);
    m_dirtyMask |= kDirtyFloatMargin;
    return m_throttler.Trigger(now);
}

bool TaskbarTransparencyViewModel::SetCapsuleHorizontalPadding(uint32_t padding, TimePoint now) noexcept
{
    m_state.capsuleHorizontalPadding = tt::ClampCapsuleHorizontalPadding(padding);
    m_dirtyMask |= kDirtyHorizontalPadding;
    return m_throttler.Trigger(now);
}

bool TaskbarTransparencyViewModel::SetCapsuleBorderColor(base::config::Color color, TimePoint now) noexcept
{
    m_state.capsuleBorderColor = color;
    m_dirtyMask |= kDirtyBorderColor;
    return m_throttler.Trigger(now);
}

bool TaskbarTransparencyViewModel::SetStateColor(TaskbarState state, base::config::Color color, TimePoint now) noexcept
{
    if (!contracts::settings::IsValidTaskbarState(state))
    {
        return false;
    }
    m_state.states[StateIndex(state)].color = color;
    m_dirtyMask |= DirtyBitForStateColor(state);
    return m_throttler.Trigger(now);
}

bool TaskbarTransparencyViewModel::SetTransitionMs(uint32_t transitionMs, TimePoint now) noexcept
{
    m_state.transitionMs = tt::ClampTransitionMs(transitionMs);
    m_dirtyMask |= kDirtyTransitionMs;
    return m_throttler.Trigger(now);
}

bool TaskbarTransparencyViewModel::FlushPendingWrites(TimePoint now) noexcept
{
    return m_throttler.Flush(now);
}

bool TaskbarTransparencyViewModel::TickThrottler(TimePoint now) noexcept
{
    return m_throttler.Tick(now);
}

void TaskbarTransparencyViewModel::CommitDirtyFields() noexcept
{
    if (m_store == nullptr || m_dirtyMask == kDirtyNone)
    {
        m_dirtyMask = kDirtyNone;
        return;
    }

    bool wroteAny = false;
    auto writeIf = [&](uint32_t bit, auto&& fn) noexcept {
        if ((m_dirtyMask & bit) != 0U)
        {
            if (SUCCEEDED(fn()))
            {
                wroteAny = true;
            }
        }
    };

    writeIf(kDirtyCornerRadius, [&] { return m_store->Set(tt::kCapsuleCornerRadius, m_state.capsuleCornerRadius); });
    writeIf(kDirtyFloatMargin, [&] { return m_store->Set(tt::kCapsuleFloatMargin, m_state.capsuleFloatMargin); });
    writeIf(kDirtyHorizontalPadding,
            [&] { return m_store->Set(tt::kCapsuleHorizontalPadding, m_state.capsuleHorizontalPadding); });
    writeIf(kDirtyBorderColor, [&] { return m_store->Set(tt::kCapsuleBorderColor, m_state.capsuleBorderColor); });
    writeIf(kDirtyTransitionMs, [&] { return m_store->Set(tt::kTransitionMs, m_state.transitionMs); });

    for (size_t i = 0U; i < kTaskbarStateCount; ++i)
    {
        const auto st = static_cast<TaskbarState>(i);
        writeIf(DirtyBitForStateColor(st), [&] { return m_store->Set(tt::ColorSetting(st), m_state.states[i].color); });
    }

    m_dirtyMask = kDirtyNone;
    if (wroteAny)
    {
        (void)m_store->BumpRevision();
    }
}

HRESULT TaskbarTransparencyViewModel::ResetAllDefaults() noexcept
{
    m_throttler.Reset();
    m_dirtyMask = kDirtyNone;

    if (m_store == nullptr)
    {
        LoadFromStore();
        return S_OK;
    }

    HRESULT firstError = S_OK;
    auto resetOne = [&](const auto& setting) noexcept {
        const HRESULT hr = m_store->Reset(setting);
        if (FAILED(hr) && SUCCEEDED(firstError))
        {
            firstError = hr;
        }
    };

    resetOne(tt::kEnabled);
    resetOne(tt::kShape);
    resetOne(tt::kExpandToFullOnMaximize);
    resetOne(tt::kCapsuleCornerRadius);
    resetOne(tt::kCapsuleFloatMargin);
    resetOne(tt::kCapsuleHorizontalPadding);
    resetOne(tt::kCapsuleBorderColor);
    for (size_t i = 0U; i < kTaskbarStateCount; ++i)
    {
        const auto st = static_cast<TaskbarState>(i);
        resetOne(tt::EffectSetting(st));
        resetOne(tt::ColorSetting(st));
        resetOne(tt::OverrideSetting(st));
    }
    resetOne(tt::kHideBorder);
    resetOne(tt::kApplyToSecondary);
    resetOne(tt::kTransitionMs);

    const HRESULT bumpHr = m_store->BumpRevision();
    if (FAILED(bumpHr) && SUCCEEDED(firstError))
    {
        firstError = bumpHr;
    }

    LoadFromStore();
    return firstError;
}

} // namespace gp::apps::settings
