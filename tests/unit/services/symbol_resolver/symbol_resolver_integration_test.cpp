#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/os/paths.h>
#include <gp/base/pe/module_identity.h>
#include <gp/base/pe/pe_image.h>
#include <gp/services/symbol_resolver/pdb_downloader.h>
#include <gp/services/symbol_resolver/pdb_parser.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <objbase.h>
#include <string>

namespace
{

namespace pe = gp::base::pe;
namespace sr = gp::services::symbol_resolver;

std::wstring MakeTempIntegrationStore()
{
    GUID guid{};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    wchar_t tempRoot[MAX_PATH] = {};
    const DWORD len = ::GetTempPathW(MAX_PATH, tempRoot);
    EXPECT_GT(len, 0U);
    return gp::base::os::JoinPath(std::wstring_view(tempRoot, len),
                                  L"GlassPill.Kernel32Sym." + gp::base::core::FormatGuid(guid));
}

} // namespace

// 联网集成测试（标签 integration）：从微软官方符号服务器真实下载 kernel32.dll 对应的 PDB 并解析 CreateFileW。
TEST(SymbolResolverIntegrationTest, DownloadsKernel32PdbAndResolvesCreateFileW)
{
    constexpr std::wstring_view kKernel32Path = L"C:\\Windows\\System32\\kernel32.dll";

    const auto tempStore = MakeTempIntegrationStore();
    ASSERT_TRUE(gp::base::os::EnsureDirectory(tempStore).Ok());
    const auto cleanupGuard = gp::base::core::MakeScopeExit([&]() noexcept {
        std::error_code ec;
        std::filesystem::remove_all(tempStore, ec);
    });

    const auto peRes = pe::PeImage::FromFile(kKernel32Path);
    ASSERT_TRUE(peRes.Ok()) << "hr=0x" << std::hex << peRes.Error();

    const auto idRes = pe::ComputeIdentity(peRes.Value(), kKernel32Path);
    ASSERT_TRUE(idRes.Ok()) << "hr=0x" << std::hex << idRes.Error();
    ASSERT_FALSE(idRes.Value().pdbName.empty());

    sr::DownloadOptions dlOpts{};
    dlOpts.localStore = tempStore;
    dlOpts.timeoutMs = 120000U;

    const auto pdbPathRes = sr::DownloadPdb(idRes.Value(), dlOpts);
    ASSERT_TRUE(pdbPathRes.Ok()) << "DownloadPdb failed: hr=0x" << std::hex << pdbPathRes.Error();
    EXPECT_NE(::GetFileAttributesW(pdbPathRes.Value().c_str()), INVALID_FILE_ATTRIBUTES);

    sr::PdbParser parser;
    ASSERT_EQ(parser.Open(pdbPathRes.Value(), idRes.Value()), S_OK);

    const auto rvaRes = parser.FindRva("CreateFileW", false);
    ASSERT_TRUE(rvaRes.Ok()) << "FindRva(CreateFileW) failed: hr=0x" << std::hex << rvaRes.Error();
    EXPECT_GT(rvaRes.Value(), 0U);
    EXPECT_TRUE(peRes.Value().IsExecutableRva(rvaRes.Value()));

    if (const auto exportRva = peRes.Value().FindExport("CreateFileW"); exportRva.has_value())
    {
        EXPECT_EQ(rvaRes.Value(), *exportRva);
    }
}
