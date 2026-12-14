#include <gp/base/core/strings.h>
#include <gp/contracts/ids/ids.h>

#include <gtest/gtest.h>

#include <array>
#include <cguid.h>
#include <format>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace
{

using namespace gp::contracts::ids;
using gp::base::core::FormatGuid;
using gp::base::core::StartsWith;
using gp::base::core::ToLower;

TEST(ContractIdsTest, KernelObjectNamesAreUniqueAndPrefixed)
{
    constexpr std::wstring_view kLocalPrefix = L"Local\\GlassPill.";

    constexpr std::array<std::wstring_view, 4> kEventNames = {
        kEngineCommandEvent,
        kEngineStatusEvent,
        kSymbolRequestEvent,
        kSymbolResponseEvent,
    };
    constexpr std::array<std::wstring_view, 4> kMutexNames = {
        kHostSingletonMutex,
        kSettingsSingletonMutex,
        kSymbolCacheMutex,
        kSymbolRequestMutex,
    };

    std::vector<std::wstring_view> kernelObjectNames;
    kernelObjectNames.push_back(kSharedStateName);
    kernelObjectNames.insert(kernelObjectNames.end(), kEventNames.begin(), kEventNames.end());
    kernelObjectNames.insert(kernelObjectNames.end(), kMutexNames.begin(), kMutexNames.end());
    kernelObjectNames.push_back(kEngineInstanceMutexFormat);

    // Windows 内核对象命名空间大小写不敏感，必须同时校验精确唯一与忽略大小写唯一
    std::set<std::wstring> normalizedNames;
    for (const std::wstring_view name : kernelObjectNames)
    {
        EXPECT_TRUE(StartsWith(name, kLocalPrefix));
        EXPECT_GT(name.size(), kLocalPrefix.size());

        const std::wstring lower = ToLower(name);
        EXPECT_FALSE(lower.empty());
        EXPECT_TRUE(normalizedNames.insert(lower).second);
    }

    EXPECT_EQ(normalizedNames.size(), kernelObjectNames.size());

    // 命名管道使用 \\.\pipe\ 命名空间前缀，不与内核对象名冲突
    EXPECT_TRUE(StartsWith(kSettingsPipeName, L"\\\\.\\pipe\\GlassPill."));
    EXPECT_FALSE(normalizedNames.contains(ToLower(kSettingsPipeName)));
}

TEST(ContractIdsTest, ClsidsAreDistinctNonNullAndFrozen)
{
    EXPECT_NE(CLSID_GlassLoaderShellService, GUID_NULL);
    EXPECT_NE(CLSID_GlassXamlTap, GUID_NULL);
    EXPECT_NE(CLSID_GlassLoaderShellService, CLSID_GlassXamlTap);

    // 锁定冻结后的 GUID 文本表示，防止后续误改导致已注册 COM / 安装包失效
    EXPECT_EQ(FormatGuid(CLSID_GlassLoaderShellService), L"{3CE5E967-7A49-4DC4-91A2-28B76087B971}");
    EXPECT_EQ(FormatGuid(CLSID_GlassXamlTap), L"{D8485532-9628-4C99-9CAE-D014DB168D38}");
}

TEST(ContractIdsTest, EngineInstanceMutexFormatWorksWithStdFormat)
{
    const std::wstring formattedPid = std::format(kEngineInstanceMutexFormat, 1234U);
    EXPECT_EQ(formattedPid, L"Local\\GlassPill.Engine.1234");
    EXPECT_TRUE(StartsWith(formattedPid, L"Local\\GlassPill."));

    const std::wstring formattedMaxDword = std::format(kEngineInstanceMutexFormat, DWORD{4294967295UL});
    EXPECT_EQ(formattedMaxDword, L"Local\\GlassPill.Engine.4294967295");
}

TEST(ContractIdsTest, ProductFileWindowAndBuildConstantsAreValid)
{
    EXPECT_EQ(std::wstring_view(kProductName), L"GlassPill");
    EXPECT_EQ(std::wstring_view(kRegistryRoot), L"Software\\GlassPill");
    EXPECT_EQ(std::wstring_view(kAppDataFolder), L"GlassPill");

    constexpr std::array<std::wstring_view, 5> kSubFolders = {
        kLogsFolder, kCacheFolder, kSymbolsFolder, kCrashFolder, kDumpsFolder,
    };
    std::set<std::wstring> folderSet;
    for (const std::wstring_view folder : kSubFolders)
    {
        EXPECT_FALSE(folder.empty());
        EXPECT_TRUE(folderSet.insert(ToLower(folder)).second);
    }

    constexpr std::array<std::wstring_view, 5> kFileNames = {
        kLoaderDllName, kHostExeName, kSettingsExeName, kSymbolCacheFile, kSymbolRequestFile,
    };
    std::set<std::wstring> fileSet;
    for (const std::wstring_view file : kFileNames)
    {
        EXPECT_FALSE(file.empty());
        EXPECT_TRUE(fileSet.insert(ToLower(file)).second);
    }

    EXPECT_FALSE(std::wstring_view(kHostWindowClass).empty());
    EXPECT_FALSE(std::wstring_view(kSettingsWindowClass).empty());
    EXPECT_NE(std::wstring_view(kHostWindowClass), std::wstring_view(kSettingsWindowClass));

    EXPECT_EQ(std::wstring_view(kTaskbarCreatedMessage), L"TaskbarCreated");
    EXPECT_EQ(std::wstring_view(kHostCommandMessage), L"GlassPill.HostCommand.v1");
    EXPECT_NE(std::wstring_view(kTaskbarCreatedMessage), std::wstring_view(kHostCommandMessage));

    EXPECT_EQ(kMinimumBuild, 22621U);
}

} // namespace
