#include <gp/base/core/error.h>

#include <gtest/gtest.h>

namespace
{

using gp::base::core::FormatHResult;
using gp::base::core::HResultFromLastError;
using gp::base::core::HResultName;

TEST(ErrorTest, HResultFromLastErrorHandlesZeroAndNonZero)
{
    ::SetLastError(ERROR_SUCCESS);
    EXPECT_EQ(HResultFromLastError(), E_FAIL);

    ::SetLastError(ERROR_ACCESS_DENIED);
    EXPECT_EQ(HResultFromLastError(), E_ACCESSDENIED);

    ::SetLastError(ERROR_FILE_NOT_FOUND);
    EXPECT_EQ(HResultFromLastError(), HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
}

TEST(ErrorTest, FormatHResultContainsHexAndDescription)
{
    const std::wstring formatted = FormatHResult(E_ACCESSDENIED);
    EXPECT_NE(formatted.find(L"0x80070005"), std::wstring::npos);
    EXPECT_NE(formatted.find(L'('), std::wstring::npos);
    EXPECT_EQ(formatted.back(), L')');
    EXPECT_EQ(formatted.find(L'\r'), std::wstring::npos);
    EXPECT_EQ(formatted.find(L'\n'), std::wstring::npos);

    // 未知自定义错误码至少保留十六进制表示
    constexpr HRESULT kCustomUnknown = static_cast<HRESULT>(0x8004DEAD);
    const std::wstring unknownFormatted = FormatHResult(kCustomUnknown);
    EXPECT_NE(unknownFormatted.find(L"0x8004DEAD"), std::wstring::npos);
}

TEST(ErrorTest, HResultNameMapsCommonAndUnknownCodes)
{
    EXPECT_EQ(HResultName(S_OK), "S_OK");
    EXPECT_EQ(HResultName(S_FALSE), "S_FALSE");
    EXPECT_EQ(HResultName(E_ACCESSDENIED), "E_ACCESSDENIED");
    EXPECT_EQ(HResultName(E_INVALIDARG), "E_INVALIDARG");
    EXPECT_EQ(HResultName(E_OUTOFMEMORY), "E_OUTOFMEMORY");
    EXPECT_EQ(HResultName(E_NOTIMPL), "E_NOTIMPL");
    EXPECT_EQ(HResultName(E_NOINTERFACE), "E_NOINTERFACE");
    EXPECT_EQ(HResultName(E_POINTER), "E_POINTER");
    EXPECT_EQ(HResultName(E_FAIL), "E_FAIL");
    EXPECT_EQ(HResultName(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)), "ERROR_FILE_NOT_FOUND");
    EXPECT_EQ(HResultName(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)), "ERROR_REVISION_MISMATCH");

    constexpr HRESULT kUnknownCode = static_cast<HRESULT>(0x8004BEEF);
    EXPECT_TRUE(HResultName(kUnknownCode).empty());
}

} // namespace
