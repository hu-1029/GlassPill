#include <gp/base/os/paths.h>
#include <gp/services/updater/updater.h>

#include <gtest/gtest.h>

#include <filesystem>
#include <set>

namespace gp::services::updater
{
namespace
{
// 固定到本仓库的纯文本文件，验证管道不得把哈希正确的未签名内容交给安装程序。
constexpr wchar_t kUrl[] =
    L"https://raw.githubusercontent.com/hu-1029/GlassPill/eaa6af2fc66f348a4ae4c3b254707c71af797285/LICENSE";
constexpr char kHash[] = "8CEB4B9EE5ADEDDE47B31E975C1D90C73AD27B6B165A1DCD80C7C545EB65B903";

std::set<std::filesystem::path> Packages(const std::filesystem::path& directory)
{
    std::set<std::filesystem::path> result;
    if (std::filesystem::exists(directory))
        for (const auto& entry : std::filesystem::directory_iterator(directory))
            if (entry.path().extension() == L".msi")
                result.insert(entry.path());
    return result;
}

TEST(UpdaterDownload, RejectsTamperingUnsignedContentAndCancellationWithoutResidue)
{
    const auto local = base::os::GetKnownFolder(FOLDERID_LocalAppData);
    ASSERT_TRUE(local.Ok());
    const auto directory = std::filesystem::path(local.Value()) / L"GlassPill" / L"updates";
    const auto before = Packages(directory);
    UpdateService service(L"GlassPill");
    AvailableUpdate update{};
    update.package = {kUrl, kHash, 35147, false};
    uint64_t received = 0;
    auto progress = [&](uint64_t bytes, uint64_t total) {
        EXPECT_GT(bytes, received);
        EXPECT_LE(bytes, total);
        received = bytes;
    };
    const auto result = service.DownloadAndVerifyAsync(update, progress);
    EXPECT_EQ(received, update.package.sizeBytes) << std::hex << result.Error();
    EXPECT_TRUE(result.Failed());
    EXPECT_NE(result.Error(), TRUST_E_BAD_DIGEST);
    EXPECT_EQ(Packages(directory), before);

    update.package.sha256[0] = '0';
    EXPECT_EQ(TRUST_E_BAD_DIGEST, service.DownloadAndVerifyAsync(update).Error());
    EXPECT_EQ(Packages(directory), before);

    std::stop_source stop;
    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_CANCELLED),
              service.DownloadAndVerifyAsync(
                         update, [&](uint64_t, uint64_t) { stop.request_stop(); }, stop.get_token())
                  .Error());
    EXPECT_EQ(Packages(directory), before);
}
} // namespace
} // namespace gp::services::updater
