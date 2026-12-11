#include <gp/base/core/strings.h>

#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <string_view>

namespace
{

using gp::base::core::EndsWith;
using gp::base::core::EndsWithIgnoreCase;
using gp::base::core::EqualsIgnoreCase;
using gp::base::core::FormatGuid;
using gp::base::core::ParseGuid;
using gp::base::core::Split;
using gp::base::core::StartsWith;
using gp::base::core::StartsWithIgnoreCase;
using gp::base::core::ToLower;
using gp::base::core::Trim;
using gp::base::core::Utf8ToWide;
using gp::base::core::WideToUtf8;

TEST(StringsTest, Utf8WideRoundTripAsciiChineseEmojiEmpty)
{
    // 空串
    EXPECT_TRUE(Utf8ToWide("").empty());
    EXPECT_TRUE(WideToUtf8(L"").empty());

    // ASCII
    const std::string asciiUtf8 = "GlassPill Core 123!@#";
    const std::wstring asciiWide = Utf8ToWide(asciiUtf8);
    EXPECT_EQ(asciiWide, L"GlassPill Core 123!@#");
    EXPECT_EQ(WideToUtf8(asciiWide), asciiUtf8);

    // 中文
    const std::wstring zhWide = L"\u900f\u660e\u4efb\u52a1\u680f\u6d4b\u8bd5";
    const std::string zhUtf8 = WideToUtf8(zhWide);
    EXPECT_FALSE(zhUtf8.empty());
    EXPECT_EQ(Utf8ToWide(zhUtf8), zhWide);

    // Emoji（UTF-16 代理对：U+1F680 火箭 + U+1F389 拉花）
    const std::string emojiUtf8 = "\xF0\x9F\x9A\x80\xF0\x9F\x8E\x89";
    const std::wstring emojiWide = Utf8ToWide(emojiUtf8);
    EXPECT_EQ(emojiWide.size(), 4U);
    EXPECT_EQ(emojiWide[0], static_cast<wchar_t>(0xD83D));
    EXPECT_EQ(emojiWide[1], static_cast<wchar_t>(0xDE80));
    EXPECT_EQ(WideToUtf8(emojiWide), emojiUtf8);
}

TEST(StringsTest, InvalidEncodingReturnsEmptyWithoutThrowing)
{
    // 非法 UTF-8 序列：孤立续字节、截断多字节、超范围首字节
    EXPECT_TRUE(Utf8ToWide("\x80\x81").empty());
    EXPECT_TRUE(Utf8ToWide("\xE4\xB8").empty());
    EXPECT_TRUE(Utf8ToWide("\xFF\xFE").empty());
    EXPECT_TRUE(Utf8ToWide("valid\xC0\xAFtail").empty());

    // 非法 UTF-16 序列：孤立高代理项、孤立低代理项
    const wchar_t loneHigh[] = {static_cast<wchar_t>(0xD800), L'A'};
    const wchar_t loneLow[] = {static_cast<wchar_t>(0xDC00), L'B'};
    EXPECT_TRUE(WideToUtf8(std::wstring_view(loneHigh, 2)).empty());
    EXPECT_TRUE(WideToUtf8(std::wstring_view(loneLow, 2)).empty());
}

TEST(StringsTest, OversizedInputReturnsFailureWithoutTruncation)
{
    // 构造长度超过 INT_MAX 的视图，验证前置长度守卫直接返回失败而不会截断或解引用
    constexpr size_t kOverIntMax = static_cast<size_t>((std::numeric_limits<int>::max)()) + 1U;
    const char dummyNarrow = 'a';
    const wchar_t dummyWide = L'a';

    const std::string_view hugeNarrow(&dummyNarrow, kOverIntMax);
    const std::wstring_view hugeWide(&dummyWide, kOverIntMax);

    EXPECT_TRUE(Utf8ToWide(hugeNarrow).empty());
    EXPECT_TRUE(WideToUtf8(hugeWide).empty());
    EXPECT_FALSE(EqualsIgnoreCase(hugeWide, hugeWide));
    EXPECT_TRUE(ToLower(hugeWide).empty());
}

TEST(StringsTest, CaseComparisonPrefixSuffixTrimSplitToLower)
{
    EXPECT_TRUE(EqualsIgnoreCase(L"Taskbar.View.DLL", L"taskbar.view.dll"));
    EXPECT_TRUE(EqualsIgnoreCase(L"", L""));
    EXPECT_FALSE(EqualsIgnoreCase(L"abc", L"abcd"));

    EXPECT_TRUE(StartsWith(L"GlassPill", L"Glass"));
    EXPECT_FALSE(StartsWith(L"GlassPill", L"glass"));
    EXPECT_TRUE(StartsWith(L"GlassPill", L""));
    EXPECT_TRUE(StartsWithIgnoreCase(L"GlassPill", L"glass"));
    EXPECT_FALSE(StartsWithIgnoreCase(L"Glass", L"GlassPill"));

    EXPECT_TRUE(EndsWith(L"GlassPill", L"Pill"));
    EXPECT_FALSE(EndsWith(L"GlassPill", L"pill"));
    EXPECT_TRUE(EndsWith(L"GlassPill", L""));
    EXPECT_TRUE(EndsWithIgnoreCase(L"GlassPill", L"PILL"));
    EXPECT_FALSE(EndsWithIgnoreCase(L"Pill", L"GlassPill"));

    EXPECT_EQ(Trim(L" \t\r\nGlassPill \v\f "), L"GlassPill");
    EXPECT_EQ(Trim(L"   \t\n  "), L"");
    EXPECT_EQ(Trim("  hello  "), "hello");
    EXPECT_EQ(Trim(""), "");

    const auto wideParts = Split(L"a,,b,", L',');
    ASSERT_EQ(wideParts.size(), 4U);
    EXPECT_EQ(wideParts[0], L"a");
    EXPECT_EQ(wideParts[1], L"");
    EXPECT_EQ(wideParts[2], L"b");
    EXPECT_EQ(wideParts[3], L"");

    const auto wideNonEmpty = Split(L",a,,b,", L',', true);
    ASSERT_EQ(wideNonEmpty.size(), 2U);
    EXPECT_EQ(wideNonEmpty[0], L"a");
    EXPECT_EQ(wideNonEmpty[1], L"b");

    EXPECT_TRUE(Split(L"", L',').empty());
    EXPECT_EQ(Split("x|y|z", '|').size(), 3U);

    EXPECT_EQ(ToLower(L"Taskbar.View.DLL_I"), L"taskbar.view.dll_i");
    EXPECT_TRUE(ToLower(L"").empty());
}

TEST(StringsTest, GuidFormatAndParseRoundTrip)
{
    const GUID kExpected = {
        0x12345678UL,
        0x9ABC,
        0xDEF0,
        {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88},
    };

    const std::wstring formatted = FormatGuid(kExpected);
    EXPECT_EQ(formatted, L"{12345678-9ABC-DEF0-1122-334455667788}");

    // 带花括号大写往返
    const auto parsedBraced = ParseGuid(formatted);
    ASSERT_TRUE(parsedBraced.has_value());
    EXPECT_TRUE(::IsEqualGUID(*parsedBraced, kExpected) != FALSE);

    // 不带花括号小写解析
    const auto parsedPlain = ParseGuid(L"12345678-9abc-def0-1122-334455667788");
    ASSERT_TRUE(parsedPlain.has_value());
    EXPECT_TRUE(::IsEqualGUID(*parsedPlain, kExpected) != FALSE);
}

TEST(StringsTest, ParseGuidRejectsInvalidStrings)
{
    EXPECT_FALSE(ParseGuid(L"").has_value());
    EXPECT_FALSE(ParseGuid(L"not-a-guid").has_value());
    // 花括号不配对
    EXPECT_FALSE(ParseGuid(L"{12345678-9ABC-DEF0-1122-334455667788").has_value());
    EXPECT_FALSE(ParseGuid(L"12345678-9ABC-DEF0-1122-334455667788}").has_value());
    // 非法十六进制字符
    EXPECT_FALSE(ParseGuid(L"{1234567G-9ABC-DEF0-1122-334455667788}").has_value());
    // 连字符错位
    EXPECT_FALSE(ParseGuid(L"{123456789-ABC-DEF0-1122-334455667788}").has_value());
    // 多余前后缀字符
    EXPECT_FALSE(ParseGuid(L" {12345678-9ABC-DEF0-1122-334455667788} ").has_value());
}

} // namespace
