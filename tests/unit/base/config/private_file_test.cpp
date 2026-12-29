#include <gp/base/config/private_file.h>
#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <objbase.h>

namespace
{
using gp::base::config::PrivateFile;
namespace fs = std::filesystem;

TEST(PrivateFileTest, ExclusiveAcrossReplacementAndRejectsCopiedOrDamagedBytes)
{
    GUID guid{};
    ASSERT_EQ(::CoCreateGuid(&guid), S_OK);
    const auto dir = fs::temp_directory_path() / gp::base::core::FormatGuid(guid);
    ASSERT_TRUE(fs::create_directory(dir));
    GP_SCOPE_EXIT
    {
        std::error_code error;
        fs::remove_all(dir, error);
    };
    const auto path = dir / L"data";
    const auto copy = dir / L"copy";
    auto file = PrivateFile::Open(path.native());
    ASSERT_TRUE(file.Ok());
    EXPECT_EQ(file.Value()->Read().Error(), HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
    const std::vector<uint8_t> bytes{0, 1, 255};
    ASSERT_EQ(file.Value()->Replace(bytes), S_OK);
    EXPECT_EQ(PrivateFile::Open(path.native()).Error(), HRESULT_FROM_WIN32(ERROR_BUSY));
    EXPECT_EQ(file.Value()->Replace({}), E_INVALIDARG);
    EXPECT_EQ(file.Value()->Read().ValueOr(std::vector<uint8_t>{}), bytes);
    file.Value().reset();

    ASSERT_TRUE(fs::copy_file(path, copy));
    auto other = PrivateFile::Open(copy.native());
    ASSERT_TRUE(other.Ok());
    EXPECT_TRUE(other.Value()->Read().Failed());
    std::ofstream(dir / L"data.new") << "interrupted";
    auto reopened = PrivateFile::Open(path.native());
    ASSERT_TRUE(reopened.Ok());
    EXPECT_EQ(reopened.Value()->Read().ValueOr(std::vector<uint8_t>{}), bytes);
    ASSERT_EQ(reopened.Value()->Replace(bytes), S_OK);
    EXPECT_FALSE(fs::exists(dir / L"data.new"));
    fs::resize_file(path, 3);
    EXPECT_TRUE(reopened.Value()->Read().Failed());
}
} // namespace
