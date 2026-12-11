#include <gp/base/config/backend.h>
#include <gp/base/config/config_store.h>
#include <gp/base/config/setting.h>
#include <gp/base/config/value.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/registry.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <objbase.h>
#include <string>

namespace
{

using gp::base::config::Color;
using gp::base::config::ColorFromArgb;
using gp::base::config::ColorToArgb;
using gp::base::config::ConfigStore;
using gp::base::config::ConfigValue;
using gp::base::config::CreateMemoryBackend;
using gp::base::config::CreateRegistryBackend;
using gp::base::config::Setting;
using gp::base::core::FormatGuid;
using gp::base::core::MakeScopeExit;
using gp::base::os::RegKey;

enum class SampleMode : uint32_t
{
    Auto = 0U,
    Light = 1U,
    Dark = 2U,
};

constexpr bool ValidateMode(const SampleMode& m) noexcept
{
    return static_cast<uint32_t>(m) <= static_cast<uint32_t>(SampleMode::Dark);
}

constexpr uint32_t ClampRange(const uint32_t& v) noexcept
{
    return std::clamp(v, 0U, 100U);
}

constexpr bool ValidateRange(const uint32_t& v) noexcept
{
    return v <= 100U;
}

constexpr bool ValidatePositiveInt(const int32_t& v) noexcept
{
    return v > 0;
}

std::wstring MakeUniqueGuidName()
{
    GUID guid = {};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    return FormatGuid(guid);
}

TEST(ConfigStoreTest, ColorArgbRoundTrip)
{
    constexpr uint32_t kArgb = 0xCC204060U;
    constexpr Color kColor = ColorFromArgb(kArgb);
    EXPECT_EQ(kColor.a, 0xCCU);
    EXPECT_EQ(kColor.r, 0x20U);
    EXPECT_EQ(kColor.g, 0x40U);
    EXPECT_EQ(kColor.b, 0x60U);
    EXPECT_EQ(ColorToArgb(kColor), kArgb);
}

TEST(ConfigStoreTest, MemoryBackendAllTypesClampValidateAndReset)
{
    auto backend = CreateMemoryBackend();
    auto* rawBackend = backend.get();
    ConfigStore store(std::move(backend));

    constexpr Setting<bool> kBoolSetting{L"General", L"Enabled", true};
    constexpr Setting<int32_t> kIntSetting{L"General", L"Offset", 10, &ValidatePositiveInt};
    constexpr Setting<uint32_t> kUintSetting{L"General", L"Opacity", 50U, &ValidateRange, &ClampRange};
    constexpr Setting<float> kFloatSetting{L"General", L"Scale", 1.0F};
    const Setting<std::wstring> kStrSetting{L"General", L"Title", L"DefaultTitle"};
    constexpr Setting<Color> kColorSetting{L"Visual", L"Accent", ColorFromArgb(0x80112233U)};
    constexpr Setting<SampleMode> kEnumSetting{L"Visual", L"Mode", SampleMode::Auto, &ValidateMode};

    // 初始读取全部返回默认值
    EXPECT_TRUE(store.Get(kBoolSetting));
    EXPECT_EQ(store.Get(kIntSetting), 10);
    EXPECT_EQ(store.Get(kUintSetting), 50U);
    EXPECT_FLOAT_EQ(store.Get(kFloatSetting), 1.0F);
    EXPECT_EQ(store.Get(kStrSetting), L"DefaultTitle");
    EXPECT_EQ(store.Get(kColorSetting), ColorFromArgb(0x80112233U));
    EXPECT_EQ(store.Get(kEnumSetting), SampleMode::Auto);
    EXPECT_EQ(store.Revision(), 0U);

    // 全部类型写入与读回
    ASSERT_TRUE(SUCCEEDED(store.Set(kBoolSetting, false)));
    ASSERT_TRUE(SUCCEEDED(store.Set(kIntSetting, 42)));
    ASSERT_TRUE(SUCCEEDED(store.Set(kUintSetting, 250U))); // clamp 到 100
    ASSERT_TRUE(SUCCEEDED(store.Set(kFloatSetting, -2.375F)));
    ASSERT_TRUE(SUCCEEDED(store.Set(kStrSetting, std::wstring(L"GlassPill-\u8bbe\u7f6e"))));
    ASSERT_TRUE(SUCCEEDED(store.Set(kColorSetting, ColorFromArgb(0xAA445566U))));
    ASSERT_TRUE(SUCCEEDED(store.Set(kEnumSetting, SampleMode::Dark)));

    EXPECT_FALSE(store.Get(kBoolSetting));
    EXPECT_EQ(store.Get(kIntSetting), 42);
    EXPECT_EQ(store.Get(kUintSetting), 100U);
    EXPECT_NEAR(store.Get(kFloatSetting), -2.375F, 0.0015F);
    EXPECT_EQ(store.Get(kStrSetting), L"GlassPill-\u8bbe\u7f6e");
    EXPECT_EQ(store.Get(kColorSetting), ColorFromArgb(0xAA445566U));
    EXPECT_EQ(store.Get(kEnumSetting), SampleMode::Dark);

    // 写入校验失败或非有限浮点返回 E_INVALIDARG
    EXPECT_EQ(store.Set(kIntSetting, -5), E_INVALIDARG);
    EXPECT_EQ(store.Set(kEnumSetting, static_cast<SampleMode>(99U)), E_INVALIDARG);
    EXPECT_EQ(store.Set(kFloatSetting, std::numeric_limits<float>::quiet_NaN()), E_INVALIDARG);

    // 后端直接写入越界值：带 clamp 的设置优先 clamp 而非回退默认值
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(L"General", L"Opacity", ConfigValue(999U))));
    EXPECT_EQ(store.Get(kUintSetting), 100U);

    // 后端直接写入非法枚举值或非法整数：validate 失败回退默认值
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(L"Visual", L"Mode", ConfigValue(77U))));
    EXPECT_EQ(store.Get(kEnumSetting), SampleMode::Auto);
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(L"General", L"Offset", ConfigValue(int32_t{-3}))));
    EXPECT_EQ(store.Get(kIntSetting), 10);

    // 后端写入错误类型：类型不符回退默认值
    ASSERT_TRUE(SUCCEEDED(rawBackend->Write(L"General", L"Enabled", ConfigValue(std::wstring(L"wrong")))));
    EXPECT_TRUE(store.Get(kBoolSetting));

    // Reset 恢复默认值且对已不存在的键幂等成功
    ASSERT_TRUE(SUCCEEDED(store.Reset(kStrSetting)));
    EXPECT_EQ(store.Get(kStrSetting), L"DefaultTitle");
    EXPECT_TRUE(SUCCEEDED(store.Reset(kStrSetting)));

    // Revision 递增
    ASSERT_TRUE(SUCCEEDED(store.BumpRevision()));
    EXPECT_EQ(store.Revision(), 1U);
    ASSERT_TRUE(SUCCEEDED(store.BumpRevision()));
    EXPECT_EQ(store.Revision(), 2U);
}

TEST(ConfigStoreTest, RegistryBackendRoundTripAndCleanup)
{
    const std::wstring guidName = MakeUniqueGuidName();
    const std::wstring parentPath = L"Software\\GlassPill.Test";
    const std::wstring testRootPath = parentPath + L"\\" + guidName;

    const auto cleanupGuard = MakeScopeExit([&]() noexcept {
        if (auto parent = RegKey::Open(HKEY_CURRENT_USER, parentPath, KEY_WRITE | DELETE); parent.Ok())
        {
            (void)parent.Value().DeleteSubTree(guidName);
        }
    });

    constexpr Setting<bool> kBoolSetting{L"General", L"Enabled", false};
    constexpr Setting<int32_t> kIntSetting{L"General", L"SignedOffset", 0};
    constexpr Setting<uint32_t> kUintSetting{L"General", L"DelayMs", 100U};
    constexpr Setting<float> kFloatSetting{L"General", L"Opacity", 0.5F};
    const Setting<std::wstring> kStrSetting{L"General", L"Locale", L"en-US"};
    constexpr Setting<Color> kColorSetting{L"Appearance", L"Tint", ColorFromArgb(0x00000000U)};
    constexpr Setting<SampleMode> kEnumSetting{L"Appearance", L"Theme", SampleMode::Auto, &ValidateMode};

    {
        ConfigStore writer(CreateRegistryBackend(HKEY_CURRENT_USER, testRootPath));
        ASSERT_TRUE(SUCCEEDED(writer.Set(kBoolSetting, true)));
        ASSERT_TRUE(SUCCEEDED(writer.Set(kIntSetting, -128)));
        ASSERT_TRUE(SUCCEEDED(writer.Set(kUintSetting, 250U)));
        ASSERT_TRUE(SUCCEEDED(writer.Set(kFloatSetting, 0.875F)));
        ASSERT_TRUE(SUCCEEDED(writer.Set(kStrSetting, std::wstring(L"zh-CN"))));
        ASSERT_TRUE(SUCCEEDED(writer.Set(kColorSetting, ColorFromArgb(0xCC102030U))));
        ASSERT_TRUE(SUCCEEDED(writer.Set(kEnumSetting, SampleMode::Light)));
        ASSERT_TRUE(SUCCEEDED(writer.BumpRevision()));
    }

    // 用全新 ConfigStore 实例重新从注册表读回验证持久化
    ConfigStore reader(CreateRegistryBackend(HKEY_CURRENT_USER, testRootPath));
    EXPECT_TRUE(reader.Get(kBoolSetting));
    EXPECT_EQ(reader.Get(kIntSetting), -128);
    EXPECT_EQ(reader.Get(kUintSetting), 250U);
    EXPECT_NEAR(reader.Get(kFloatSetting), 0.875F, 0.0015F);
    EXPECT_EQ(reader.Get(kStrSetting), L"zh-CN");
    EXPECT_EQ(reader.Get(kColorSetting), ColorFromArgb(0xCC102030U));
    EXPECT_EQ(reader.Get(kEnumSetting), SampleMode::Light);
    EXPECT_EQ(reader.Revision(), 1U);

    ASSERT_TRUE(SUCCEEDED(reader.Reset(kStrSetting)));
    EXPECT_EQ(reader.Get(kStrSetting), L"en-US");
}

} // namespace
