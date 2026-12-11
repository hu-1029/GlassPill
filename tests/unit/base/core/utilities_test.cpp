#include <gp/base/core/assert.h>
#include <gp/base/core/noncopyable.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/win32.h>

#include <gtest/gtest.h>

#include <type_traits>
#include <utility>

namespace
{

using gp::base::core::MakeScopeExit;
using gp::base::core::NonCopyable;
using gp::base::core::NonMovable;
using gp::base::core::ReportAssertFailure;

class CopyDisabledType : private NonCopyable
{
  public:
    int value = 0;
};

class MoveDisabledType : private NonMovable
{
  public:
    int value = 0;
};

static_assert(!std::is_copy_constructible_v<CopyDisabledType>);
static_assert(!std::is_copy_assignable_v<CopyDisabledType>);
static_assert(std::is_move_constructible_v<CopyDisabledType>);
static_assert(std::is_move_assignable_v<CopyDisabledType>);

static_assert(!std::is_copy_constructible_v<MoveDisabledType>);
static_assert(!std::is_copy_assignable_v<MoveDisabledType>);
static_assert(!std::is_move_constructible_v<MoveDisabledType>);
static_assert(!std::is_move_assignable_v<MoveDisabledType>);

TEST(ScopeExitTest, ExecutesOnNormalExit)
{
    int count = 0;
    {
        auto guard = MakeScopeExit([&]() noexcept { ++count; });
        EXPECT_TRUE(guard.Active());
        EXPECT_EQ(count, 0);
    }
    EXPECT_EQ(count, 1);
}

TEST(ScopeExitTest, DismissPreventsExecution)
{
    int count = 0;
    {
        auto guard = MakeScopeExit([&]() noexcept { ++count; });
        guard.Dismiss();
        EXPECT_FALSE(guard.Active());
    }
    EXPECT_EQ(count, 0);
}

TEST(ScopeExitTest, MoveTransfersOwnershipOnce)
{
    int count = 0;
    {
        auto first = MakeScopeExit([&]() noexcept { ++count; });
        {
            auto second = std::move(first);
            EXPECT_FALSE(first.Active());
            EXPECT_TRUE(second.Active());
            EXPECT_EQ(count, 0);
        }
        EXPECT_EQ(count, 1);
    }
    EXPECT_EQ(count, 1);
}

TEST(ScopeExitTest, MacroRunsInReverseOrder)
{
    int order = 0;
    {
        GP_SCOPE_EXIT
        {
            order = order * 10 + 1;
        };
        GP_SCOPE_EXIT
        {
            order = order * 10 + 2;
        };
    }
    EXPECT_EQ(order, 21);
}

TEST(AssertTest, PassingConditionAndSafeReporting)
{
    GP_ASSERT(true);
    int x = 10;
    GP_ASSERT(x == 10);

    // 直接调用底层上报函数验证不崩溃、不终止进程（含空指针防御）
    ReportAssertFailure("test_expression", __FILE__, __LINE__, __func__);
    ReportAssertFailure(nullptr, nullptr, 0, nullptr);

#if !defined(_DEBUG)
    // Release 构建下断言失败仅记录到 OutputDebugStringW 并继续执行，绝不终止进程
    GP_ASSERT(false);
#endif
}

TEST(Win32HeaderTest, BasicTypesAvailable)
{
    // 验证 win32.h 正确提供 <windows.h> 与 <winternl.h> 类型定义
    UNICODE_STRING us = {};
    EXPECT_EQ(us.Length, 0U);
    EXPECT_EQ(us.Buffer, nullptr);
}

} // namespace
