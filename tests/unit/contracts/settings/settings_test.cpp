#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>
#include <gp/contracts/settings/general.h>
#include <gp/contracts/settings/schema.h>
#include <gp/contracts/settings/taskbar_transparency.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{

namespace general = gp::contracts::settings::general;
namespace tb = gp::contracts::settings::taskbar_transparency;

using gp::base::config::Color;
using gp::base::config::ColorFromArgb;
using gp::base::config::ConfigStore;
using gp::base::config::ConfigValue;
using gp::base::config::CreateMemoryBackend;
using gp::base::config::Setting;
using gp::base::core::ToLower;
using gp::contracts::settings::EarlyAttachMode;
using gp::contracts::settings::IsValidTaskbarEffect;
using gp::contracts::settings::IsValidTaskbarShape;
using gp::contracts::settings::IsValidTaskbarState;
using gp::contracts::settings::kSchemaVersion;
using gp::contracts::settings::kTaskbarStateCount;
using gp::contracts::settings::LogLevel;
using gp::contracts::settings::TaskbarEffect;
using gp::contracts::settings::TaskbarShape;
using gp::contracts::settings::TaskbarState;
using gp::contracts::settings::UiLanguage;

// 编译期校验：辅助函数可在 constexpr 上下文求值，且与具体状态描述符一致
static_assert(kSchemaVersion == 1U);
static_assert(tb::EffectSetting(TaskbarState::Desktop).key == L"Desktop.Effect");
static_assert(tb::EffectSetting(TaskbarState::Desktop).defaultValue == TaskbarEffect::Transparent);
static_assert(tb::ColorSetting(TaskbarState::Desktop).key == L"Desktop.Color");
static_assert(tb::ColorSetting(TaskbarState::Desktop).defaultValue == ColorFromArgb(0x00000000U));
static_assert(tb::OverrideSetting(TaskbarState::Desktop).key == L"Desktop.Override");
static_assert(tb::EffectSetting(TaskbarState::Maximized).defaultValue == TaskbarEffect::SystemDefault);
static_assert(tb::ColorSetting(TaskbarState::Maximized).defaultValue == ColorFromArgb(0xCC202020U));
static_assert(tb::OverrideSetting(TaskbarState::Maximized).defaultValue);
static_assert(!tb::OverrideSetting(TaskbarState::StartOpen).defaultValue);
static_assert(!tb::OverrideSetting(TaskbarState::SearchOpen).defaultValue);
static_assert(!tb::OverrideSetting(TaskbarState::TaskViewOpen).defaultValue);

// 编译期锁定 contracts::settings::LogLevel 与 gp::base::log::LogLevel 数值映射一致
static_assert(static_cast<uint32_t>(LogLevel::Trace) == static_cast<uint32_t>(gp::base::log::LogLevel::Trace));
static_assert(static_cast<uint32_t>(LogLevel::Debug) == static_cast<uint32_t>(gp::base::log::LogLevel::Debug));
static_assert(static_cast<uint32_t>(LogLevel::Info) == static_cast<uint32_t>(gp::base::log::LogLevel::Info));
static_assert(static_cast<uint32_t>(LogLevel::Warn) == static_cast<uint32_t>(gp::base::log::LogLevel::Warn));
static_assert(static_cast<uint32_t>(LogLevel::Error) == static_cast<uint32_t>(gp::base::log::LogLevel::Error));
static_assert(static_cast<uint32_t>(LogLevel::Fatal) == static_cast<uint32_t>(gp::base::log::LogLevel::Fatal));
static_assert(static_cast<uint32_t>(LogLevel::Off) == static_cast<uint32_t>(gp::base::log::LogLevel::Off));

struct SettingKeyEntry
{
    std::wstring_view section;
    std::wstring_view key;
};

template <class T> void RegisterAndValidateDefault(const Setting<T>& setting, std::vector<SettingKeyEntry>& entries)
{
    entries.push_back(SettingKeyEntry{setting.section, setting.key});
    EXPECT_FALSE(setting.section.empty());
    EXPECT_FALSE(setting.key.empty());

    if (setting.clamp != nullptr)
    {
        EXPECT_EQ(setting.clamp(setting.defaultValue), setting.defaultValue);
    }
    if (setting.validate != nullptr)
    {
        EXPECT_TRUE(setting.validate(setting.defaultValue));
    }
}

TEST(ContractSettingsTest, AllSectionKeyPairsAreUniqueAndDefaultsPassValidate)
{
    std::vector<SettingKeyEntry> allEntries;

    // 通用设置（6 项）
    RegisterAndValidateDefault(general::kEnabled, allEntries);
    RegisterAndValidateDefault(general::kLanguage, allEntries);
    RegisterAndValidateDefault(general::kLogLevel, allEntries);
    RegisterAndValidateDefault(general::kForceSafeMode, allEntries);
    RegisterAndValidateDefault(general::kEarlyAttachMode, allEntries);
    RegisterAndValidateDefault(general::kCheckUpdates, allEntries);

    // 透明任务栏基础与胶囊设置（7 项）
    RegisterAndValidateDefault(tb::kEnabled, allEntries);
    RegisterAndValidateDefault(tb::kShape, allEntries);
    RegisterAndValidateDefault(tb::kExpandToFullOnMaximize, allEntries);
    RegisterAndValidateDefault(tb::kCapsuleCornerRadius, allEntries);
    RegisterAndValidateDefault(tb::kCapsuleFloatMargin, allEntries);
    RegisterAndValidateDefault(tb::kCapsuleHorizontalPadding, allEntries);
    RegisterAndValidateDefault(tb::kCapsuleBorderColor, allEntries);

    // 透明任务栏 5 种状态 x 3 项（15 项），同时验证 TaskbarState 可连续作为数组下标使用
    for (uint32_t stateIdx = 0U; stateIdx < kTaskbarStateCount; ++stateIdx)
    {
        const auto state = static_cast<TaskbarState>(stateIdx);
        EXPECT_TRUE(IsValidTaskbarState(state));
        RegisterAndValidateDefault(tb::EffectSetting(state), allEntries);
        RegisterAndValidateDefault(tb::ColorSetting(state), allEntries);
        RegisterAndValidateDefault(tb::OverrideSetting(state), allEntries);
    }

    // 透明任务栏其余设置（3 项）
    RegisterAndValidateDefault(tb::kHideBorder, allEntries);
    RegisterAndValidateDefault(tb::kApplyToSecondary, allEntries);
    RegisterAndValidateDefault(tb::kTransitionMs, allEntries);

    EXPECT_EQ(allEntries.size(), 31U);

    // 注册表键名大小写不敏感，校验 (section, key) 忽略大小写全局唯一
    std::set<std::pair<std::wstring, std::wstring>> uniquePairs;
    for (const SettingKeyEntry& entry : allEntries)
    {
        const auto pair = std::make_pair(ToLower(entry.section), ToLower(entry.key));
        EXPECT_TRUE(uniquePairs.insert(pair).second);
    }
    EXPECT_EQ(uniquePairs.size(), allEntries.size());
}

TEST(ContractSettingsTest, ClampAndInvalidEnumFallbackWorkViaConfigStore)
{
    auto backend = CreateMemoryBackend();
    auto* rawBackend = backend.get();
    ASSERT_NE(rawBackend, nullptr);
    ConfigStore store(std::move(backend));

    // TransitionMs 限幅（0–1000）
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kTransitionMs, 5000U)));
    EXPECT_EQ(store.Get(tb::kTransitionMs), 1000U);

    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kTransitionMs.key, ConfigValue{99999U})));
    EXPECT_EQ(store.Get(tb::kTransitionMs), 1000U);

    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kTransitionMs, 0U)));
    EXPECT_EQ(store.Get(tb::kTransitionMs), 0U);

    // 椭圆胶囊几何参数限幅（圆角 0–48、间隙 0–16、内边距 4–36）
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kCapsuleCornerRadius, 128U)));
    EXPECT_EQ(store.Get(tb::kCapsuleCornerRadius), 48U);

    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kCapsuleFloatMargin, 64U)));
    EXPECT_EQ(store.Get(tb::kCapsuleFloatMargin), 16U);

    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kCapsuleHorizontalPadding, 0U)));
    EXPECT_EQ(store.Get(tb::kCapsuleHorizontalPadding), 4U);
    ASSERT_TRUE(SUCCEEDED(store.Set(tb::kCapsuleHorizontalPadding, 99U)));
    EXPECT_EQ(store.Get(tb::kCapsuleHorizontalPadding), 36U);

    // 非法 Effect 写入被拒绝；直接写入后端越界值时读取回退默认值
    constexpr auto kInvalidEffect = static_cast<TaskbarEffect>(99U);
    EXPECT_FALSE(IsValidTaskbarEffect(kInvalidEffect));
    EXPECT_EQ(store.Set(tb::kDesktopEffect, kInvalidEffect), E_INVALIDARG);
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kDesktopEffect.key, ConfigValue{99U})));
    EXPECT_EQ(store.Get(tb::kDesktopEffect), TaskbarEffect::Transparent);

    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kMaximizedEffect.key, ConfigValue{77U})));
    EXPECT_EQ(store.Get(tb::kMaximizedEffect), TaskbarEffect::SystemDefault);

    // 非法 Shape 写入被拒绝，后端越界值回退 FullWidth
    constexpr auto kInvalidShape = static_cast<TaskbarShape>(42U);
    EXPECT_FALSE(IsValidTaskbarShape(kInvalidShape));
    EXPECT_EQ(store.Set(tb::kShape, kInvalidShape), E_INVALIDARG);
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(tb::kSection, tb::kShape.key, ConfigValue{42U})));
    EXPECT_EQ(store.Get(tb::kShape), TaskbarShape::FullWidth);

    // 通用设置中的非法枚举同样回退默认值
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(general::kSection, general::kLanguage.key, ConfigValue{88U})));
    EXPECT_EQ(store.Get(general::kLanguage), UiLanguage::Auto);

    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(general::kSection, general::kLogLevel.key, ConfigValue{88U})));
    EXPECT_EQ(store.Get(general::kLogLevel), LogLevel::Info);

    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(general::kSection, general::kEarlyAttachMode.key, ConfigValue{88U})));
    EXPECT_EQ(store.Get(general::kEarlyAttachMode), EarlyAttachMode::ShellServiceObject);

    // 越界 TaskbarState 辅助函数安全回退至 Desktop 描述符
    constexpr auto kInvalidState = static_cast<TaskbarState>(99U);
    EXPECT_FALSE(IsValidTaskbarState(kInvalidState));
    EXPECT_EQ(tb::EffectSetting(kInvalidState).key, tb::kDesktopEffect.key);
    EXPECT_EQ(tb::ColorSetting(kInvalidState).key, tb::kDesktopColor.key);
    EXPECT_EQ(tb::OverrideSetting(kInvalidState).key, tb::kDesktopOverride.key);
}

TEST(ContractSettingsTest, EmptyMemoryStoreReturnsAllExpectedDefaults)
{
    ConfigStore store(CreateMemoryBackend());

    // 通用设置默认值
    EXPECT_TRUE(store.Get(general::kEnabled));
    EXPECT_EQ(store.Get(general::kLanguage), UiLanguage::Auto);
    EXPECT_EQ(store.Get(general::kLogLevel), LogLevel::Info);
    EXPECT_FALSE(store.Get(general::kForceSafeMode));
    EXPECT_EQ(store.Get(general::kEarlyAttachMode), EarlyAttachMode::ShellServiceObject);
    EXPECT_TRUE(store.Get(general::kCheckUpdates));

    // 透明任务栏基础与胶囊默认值
    EXPECT_TRUE(store.Get(tb::kEnabled));
    EXPECT_EQ(store.Get(tb::kShape), TaskbarShape::FullWidth);
    EXPECT_TRUE(store.Get(tb::kExpandToFullOnMaximize));
    EXPECT_EQ(store.Get(tb::kCapsuleCornerRadius), 24U);
    EXPECT_EQ(store.Get(tb::kCapsuleFloatMargin), 4U);
    EXPECT_EQ(store.Get(tb::kCapsuleHorizontalPadding), 12U);
    EXPECT_EQ(store.Get(tb::kCapsuleBorderColor), ColorFromArgb(0x33FFFFFFU));

    // 各状态默认值
    EXPECT_EQ(store.Get(tb::EffectSetting(TaskbarState::Desktop)), TaskbarEffect::Transparent);
    EXPECT_EQ(store.Get(tb::ColorSetting(TaskbarState::Desktop)), ColorFromArgb(0x00000000U));
    EXPECT_TRUE(store.Get(tb::OverrideSetting(TaskbarState::Desktop)));

    EXPECT_EQ(store.Get(tb::EffectSetting(TaskbarState::Maximized)), TaskbarEffect::SystemDefault);
    EXPECT_EQ(store.Get(tb::ColorSetting(TaskbarState::Maximized)), ColorFromArgb(0xCC202020U));
    EXPECT_TRUE(store.Get(tb::OverrideSetting(TaskbarState::Maximized)));

    EXPECT_EQ(store.Get(tb::EffectSetting(TaskbarState::StartOpen)), TaskbarEffect::Acrylic);
    EXPECT_EQ(store.Get(tb::ColorSetting(TaskbarState::StartOpen)), ColorFromArgb(0xCC202020U));
    EXPECT_FALSE(store.Get(tb::OverrideSetting(TaskbarState::StartOpen)));

    EXPECT_EQ(store.Get(tb::EffectSetting(TaskbarState::SearchOpen)), TaskbarEffect::Acrylic);
    EXPECT_EQ(store.Get(tb::ColorSetting(TaskbarState::SearchOpen)), ColorFromArgb(0xCC202020U));
    EXPECT_FALSE(store.Get(tb::OverrideSetting(TaskbarState::SearchOpen)));

    EXPECT_EQ(store.Get(tb::EffectSetting(TaskbarState::TaskViewOpen)), TaskbarEffect::Acrylic);
    EXPECT_EQ(store.Get(tb::ColorSetting(TaskbarState::TaskViewOpen)), ColorFromArgb(0xCC202020U));
    EXPECT_FALSE(store.Get(tb::OverrideSetting(TaskbarState::TaskViewOpen)));

    // 其他默认值
    EXPECT_TRUE(store.Get(tb::kHideBorder));
    EXPECT_TRUE(store.Get(tb::kApplyToSecondary));
    EXPECT_EQ(store.Get(tb::kTransitionMs), 167U);
}

} // namespace
