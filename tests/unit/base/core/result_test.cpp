#include <gp/base/core/result.h>

#include <gtest/gtest.h>

#include <memory>
#include <string>

namespace
{

using gp::Fail;
using gp::Ok;
using gp::Result;

Result<int> ReturnSuccessInt(int v)
{
    return Ok(v);
}

Result<int> ReturnFailedInt(HRESULT hr)
{
    return Fail(hr);
}

Result<std::wstring> PropagateIntToString(Result<int> input, int& sideEffectCount)
{
    GP_RETURN_IF_FAILED_RESULT(input);
    ++sideEffectCount;
    return Ok(std::to_wstring(input.Value()));
}

Result<void> PropagateIntToVoid(bool shouldFail, int& evalCount)
{
    auto makeResult = [&]() -> Result<int> {
        ++evalCount;
        return shouldFail ? Result<int>(Fail(E_ACCESSDENIED)) : Ok(100);
    };
    GP_RETURN_IF_FAILED_RESULT(makeResult());
    return Ok();
}

TEST(ResultTest, SuccessValueAndQueries)
{
    const Result<int> res = Ok(42);
    EXPECT_TRUE(res.Ok());
    EXPECT_FALSE(res.Failed());
    EXPECT_TRUE(static_cast<bool>(res));
    EXPECT_EQ(res.Error(), S_OK);
    EXPECT_EQ(res.Value(), 42);
    EXPECT_EQ(res.ValueOr(7), 42);
}

TEST(ResultTest, FailureErrorAndValueOr)
{
    const Result<int> res = ReturnFailedInt(E_INVALIDARG);
    EXPECT_FALSE(res.Ok());
    EXPECT_TRUE(res.Failed());
    EXPECT_FALSE(static_cast<bool>(res));
    EXPECT_EQ(res.Error(), E_INVALIDARG);
    EXPECT_EQ(res.ValueOr(99), 99);

    // 传入成功 HRESULT 给 Fail 时，应归一化为 E_FAIL
    const Result<int> normalized = Fail(S_OK);
    EXPECT_TRUE(normalized.Failed());
    EXPECT_EQ(normalized.Error(), E_FAIL);

    // 显式模板参数 Fail<T> 构造
    const auto explicitFail = Fail<std::string>(E_OUTOFMEMORY);
    EXPECT_TRUE(explicitFail.Failed());
    EXPECT_EQ(explicitFail.Error(), E_OUTOFMEMORY);
    EXPECT_EQ(explicitFail.ValueOr("fallback"), "fallback");
}

TEST(ResultTest, SupportsMoveOnlyType)
{
    Result<std::unique_ptr<int>> okRes = Ok(std::make_unique<int>(123));
    ASSERT_TRUE(okRes.Ok());
    auto movedPtr = std::move(okRes).Value();
    ASSERT_NE(movedPtr, nullptr);
    EXPECT_EQ(*movedPtr, 123);

    Result<std::unique_ptr<int>> failRes = Fail(E_FAIL);
    auto fallbackPtr = std::move(failRes).ValueOr(std::make_unique<int>(456));
    ASSERT_NE(fallbackPtr, nullptr);
    EXPECT_EQ(*fallbackPtr, 456);
}

TEST(ResultTest, SupportsHResultAsValueType)
{
    // 确保 T 为 HRESULT 时不会与内部错误存储发生类型冲突
    const Result<HRESULT> okRes = Ok(S_FALSE);
    EXPECT_TRUE(okRes.Ok());
    EXPECT_EQ(okRes.Value(), S_FALSE);
    EXPECT_EQ(okRes.Error(), S_OK);

    const Result<HRESULT> failRes = Fail(E_ABORT);
    EXPECT_TRUE(failRes.Failed());
    EXPECT_EQ(failRes.Error(), E_ABORT);
}

TEST(ResultTest, VoidSpecialization)
{
    const Result<void> okRes = Ok();
    EXPECT_TRUE(okRes.Ok());
    EXPECT_FALSE(okRes.Failed());
    EXPECT_TRUE(static_cast<bool>(okRes));
    EXPECT_EQ(okRes.Error(), S_OK);
    okRes.Value();

    const Result<void> failRes = Fail(E_ACCESSDENIED);
    EXPECT_FALSE(failRes.Ok());
    EXPECT_TRUE(failRes.Failed());
    EXPECT_EQ(failRes.Error(), E_ACCESSDENIED);

    const Result<void> normalizedFail = Fail(S_OK);
    EXPECT_TRUE(normalizedFail.Failed());
    EXPECT_EQ(normalizedFail.Error(), E_FAIL);

    EXPECT_TRUE(Result<void>::FromHResult(S_OK).Ok());
    EXPECT_TRUE(Result<void>::FromHResult(S_FALSE).Ok());
    EXPECT_EQ(Result<void>::FromHResult(E_NOTIMPL).Error(), E_NOTIMPL);
}

TEST(ResultTest, ReturnIfFailedMacroEarlyReturnsAndEvaluatesOnce)
{
    int sideEffects = 0;
    const auto failOut = PropagateIntToString(ReturnFailedInt(E_POINTER), sideEffects);
    EXPECT_TRUE(failOut.Failed());
    EXPECT_EQ(failOut.Error(), E_POINTER);
    EXPECT_EQ(sideEffects, 0);

    const auto okOut = PropagateIntToString(ReturnSuccessInt(77), sideEffects);
    ASSERT_TRUE(okOut.Ok());
    EXPECT_EQ(okOut.Value(), L"77");
    EXPECT_EQ(sideEffects, 1);

    int evalCount = 0;
    const auto voidFail = PropagateIntToVoid(true, evalCount);
    EXPECT_TRUE(voidFail.Failed());
    EXPECT_EQ(voidFail.Error(), E_ACCESSDENIED);
    EXPECT_EQ(evalCount, 1);

    evalCount = 0;
    const auto voidOk = PropagateIntToVoid(false, evalCount);
    EXPECT_TRUE(voidOk.Ok());
    EXPECT_EQ(evalCount, 1);
}

} // namespace
