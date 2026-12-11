// 示例单元测试：验证 C++20 标准库特性与 WIL 基础资源封装在测试链路下可用。

// wil/resource.h 依赖 Win32 句柄与 API 声明，保持 windows.h 前置
// clang-format off
#include <windows.h>
#include <wil/resource.h>
// clang-format on

#include <gtest/gtest.h>

#include <array>
#include <numeric>
#include <span>
#include <string_view>

namespace
{

int SumSpan(std::span<const int> values) noexcept
{
    return std::accumulate(values.begin(), values.end(), 0);
}

TEST(SmokeTest, Cpp20SpanAndStringView)
{
    constexpr std::array<int, 4> kNumbers = {1, 2, 3, 4};
    const std::span<const int> view(kNumbers);

    EXPECT_EQ(view.size(), 4U);
    EXPECT_EQ(SumSpan(view.subspan(1, 2)), 5);

    constexpr std::string_view kProduct = "GlassPill";
    EXPECT_TRUE(kProduct.starts_with("Glass"));
    EXPECT_TRUE(kProduct.ends_with("Pill"));
}

TEST(SmokeTest, WilUniqueHandleDefaultInvalidAndLifecycle)
{
    wil::unique_handle defaultHandle;
    EXPECT_FALSE(defaultHandle.is_valid());
    EXPECT_EQ(defaultHandle.get(), nullptr);

    wil::unique_handle eventHandle(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    ASSERT_TRUE(eventHandle.is_valid());

    eventHandle.reset();
    EXPECT_FALSE(eventHandle.is_valid());
}

} // namespace
