#include <gp/base/core/scope.h>
#include <gp/services/updater/updater.h>
#include <gp/services/updater/verifier.h>

#include <gtest/gtest.h>

#include <array>
#include <fstream>
#include <nlohmann/json.hpp>

namespace gp::services::updater
{
namespace
{
constexpr char kAbc[] = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

nlohmann::json Document()
{
    return {
        {"schemaVersion", 1},
        {"channel", "stable"},
        {"latestVersion", "1.0.1.0"},
        {"minOsBuild", 22621},
        {"releaseDate", "2026-12-27"},
        {"releaseNotesZh", "安全修复"},
        {"releaseNotesEn", "Security fix"},
        {"packages",
         {{"x64",
           {{"url", "https://example.org/setup.msi?x=1"}, {"sha256", kAbc}, {"sizeBytes", 3}, {"mandatory", false}}}}}};
}

TEST(UpdaterManifest, SelectsNativePackageAndIgnoresExtensions)
{
    auto doc = Document();
    doc["future"] = {{"a", {1, 2, 3}}};
    auto& packages = doc["packages"];
    packages["arm64"] = packages["x64"];
    packages["arm64"]["mandatory"] = true;
    packages["arm64"]["url"] = "https://example.org/arm64.msi";
    packages["x64"]["extra"] = true;
    packages["newArch"] = {};
    const auto result = ParseManifest(doc.dump());
    ASSERT_TRUE(result.Ok());
    const auto& manifest = result.Value();
    EXPECT_EQ(manifest.latestVersion, (FileVersion{1, 0, 1, 0}));
    EXPECT_EQ(manifest.minOsBuild, 22621U);
    EXPECT_EQ(manifest.releaseNotesZh, "安全修复");
    auto* x64 = manifest.PackageFor(IMAGE_FILE_MACHINE_AMD64);
    auto* arm64 = manifest.PackageFor(IMAGE_FILE_MACHINE_ARM64);
    ASSERT_NE(x64, nullptr);
    ASSERT_NE(arm64, nullptr);
    EXPECT_EQ(x64->url, L"https://example.org/setup.msi?x=1");
    EXPECT_FALSE(x64->mandatory);
    EXPECT_EQ(arm64->url, L"https://example.org/arm64.msi");
    EXPECT_TRUE(arm64->mandatory);
    EXPECT_EQ(manifest.PackageFor(IMAGE_FILE_MACHINE_I386), nullptr);
    packages.erase("x64");
    doc["channel"] = "beta";
    const auto armOnly = ParseManifest(doc.dump());
    ASSERT_TRUE(armOnly.Ok());
    EXPECT_EQ(armOnly.Value().PackageFor(IMAGE_FILE_MACHINE_AMD64), nullptr);
}

TEST(UpdaterManifest, RequiresAllFields)
{
    const auto original = Document();
    for (const auto& item : original.items())
    {
        auto copy = original;
        copy.erase(item.key());
        EXPECT_TRUE(ParseManifest(copy.dump()).Failed()) << item.key();
    }
    for (const auto& item : original["packages"]["x64"].items())
    {
        auto copy = original;
        copy["packages"]["x64"].erase(item.key());
        EXPECT_TRUE(ParseManifest(copy.dump()).Failed()) << item.key();
    }
}

TEST(UpdaterManifest, RejectsAmbiguousMalformedOrInsecureInput)
{
    EXPECT_TRUE(ParseManifest("{").Failed());
    EXPECT_TRUE(ParseManifest("{\"channel\":\"beta\"," + Document().dump().substr(1)).Failed());
    EXPECT_TRUE(ParseManifest(std::string(1000, '[') + "1" + std::string(1000, ']')).Failed());
    for (auto version : {"1.0.1", "65536.1.0.0", "1..1.0", "1.0.1.0x", "1.0.-1.0", "1.0.1.0.0"})
    {
        auto doc = Document();
        doc["latestVersion"] = version;
        EXPECT_TRUE(ParseManifest(doc.dump()).Failed()) << version;
    }
    for (auto url : {"http://example.org/a", "https://user@example.org/a", "https:///a", "https://host/a\r\nb"})
    {
        auto doc = Document();
        doc["packages"]["x64"]["url"] = url;
        EXPECT_TRUE(ParseManifest(doc.dump()).Failed()) << url;
    }
    for (const auto& change : nlohmann::json::array({{{"sizeBytes", -1}},
                                                     {{"sizeBytes", 0}},
                                                     {{"sizeBytes", 1.5}},
                                                     {{"mandatory", "false"}},
                                                     {{"sha256", std::string(64, 'z')}}}))
    {
        auto doc = Document();
        doc["packages"]["x64"].update(change);
        EXPECT_TRUE(ParseManifest(doc.dump()).Failed()) << change.dump();
    }
    auto doc = Document();
    doc["minOsBuild"] = 1ULL << 32;
    EXPECT_TRUE(ParseManifest(doc.dump()).Failed());
    doc = Document();
    doc["schemaVersion"] = 2;
    EXPECT_TRUE(ParseManifest(doc.dump()).Failed());
}

TEST(UpdaterManifest, ComparesAllComponentsNumerically)
{
    constexpr FileVersion versions[] = {{0, 1, 0}, {0, 1, 1}, {0, 2, 0}, {0, 10, 0}, {1, 0, 0}, {1, 0, 0, 1}};
    for (size_t i = 0; i < std::size(versions); ++i)
        for (size_t j = 0; j < std::size(versions); ++j)
            EXPECT_EQ(IsNewerVersion(versions[i], versions[j]), i < j);
}

TEST(UpdaterVerifier, KnownVectorsTamperAndUnsignedFile)
{
    wchar_t temp[MAX_PATH]{};
    wchar_t path[MAX_PATH]{};
    ASSERT_GT(::GetTempPathW(MAX_PATH, temp), 0U);
    ASSERT_NE(::GetTempFileNameW(temp, L"gpu", 0, path), 0U);
    const auto cleanup = base::core::MakeScopeExit([&]() noexcept { ::DeleteFileW(path); });
    EXPECT_EQ(S_OK, VerifyFileSha256(path, "E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855"));
    ASSERT_TRUE(std::ofstream(path, std::ios::binary) << "abc");
    EXPECT_EQ(S_OK, VerifyFileSha256(path, kAbc));
    EXPECT_EQ(E_INVALIDARG, VerifyFileSha256(path, "abc"));
    EXPECT_EQ(E_INVALIDARG, VerifyFileSha256(path, std::string(64, 'x')));
    ASSERT_TRUE(std::ofstream(path, std::ios::binary) << "abd");
    EXPECT_EQ(TRUST_E_BAD_DIGEST, VerifyFileSha256(path, kAbc));
    EXPECT_TRUE(FAILED(VerifyAuthenticodeSignature(path, L"Microsoft Windows")));
    ASSERT_TRUE(std::ofstream(path, std::ios::binary) << std::string(1000000, 'a'));
    EXPECT_EQ(S_OK, VerifyFileSha256(path, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));
}

TEST(UpdaterService, RejectsUnsafeRequestsWithoutNetworkOrInstaller)
{
    UpdateService service(L"GlassPill");
    CheckOptions options{L"http://example.org/manifest.json", {}};
    EXPECT_EQ(E_INVALIDARG, service.CheckAsync(options).Error());
    AvailableUpdate update{};
    update.package = {L"http://example.org/setup.msi", kAbc, 3, false};
    EXPECT_EQ(E_INVALIDARG, service.DownloadAndVerifyAsync(update).Error());
    update.package.url = L"https://example.org/setup.msi";
    EXPECT_EQ(E_INVALIDARG, UpdateService(L"").DownloadAndVerifyAsync(update).Error());
    std::stop_source stop;
    stop.request_stop();
    options.manifestUrl = L"https://example.org/manifest.json";
    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_CANCELLED), service.CheckAsync(options, stop.get_token()).Error());
    EXPECT_EQ(HRESULT_FROM_WIN32(ERROR_CANCELLED),
              service.DownloadAndVerifyAsync(update, {}, stop.get_token()).Error());
    EXPECT_EQ(E_ACCESSDENIED, service.LaunchInstaller(L""));
    EXPECT_EQ(E_ACCESSDENIED, service.LaunchInstaller(L"C:\\unverified.msi", true));
}

TEST(UpdaterSignature, SystemNotepad)
{
    wchar_t system[MAX_PATH]{};
    ASSERT_GT(::GetSystemDirectoryW(system, MAX_PATH), 0U);
    const auto path = std::wstring(system) + L"\\notepad.exe";
    EXPECT_EQ(S_OK, VerifyAuthenticodeSignature(path, L"Microsoft Windows"));
    EXPECT_EQ(TRUST_E_SUBJECT_NOT_TRUSTED, VerifyAuthenticodeSignature(path, L"Microsoft"));
    EXPECT_EQ(E_INVALIDARG, VerifyAuthenticodeSignature(path, L""));
}
} // namespace
} // namespace gp::services::updater
