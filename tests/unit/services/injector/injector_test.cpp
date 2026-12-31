#include <gp/base/core/strings.h>
#include <gp/base/os/file_version.h>
#include <gp/base/os/module.h>
#include <gp/base/os/paths.h>
#include <gp/contracts/ipc/shared_state.h>
#include <gp/services/injector/injector.h>

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <objbase.h>
#include <string>
#include <string_view>

namespace
{

using gp::base::os::EnsureDirectory;
using gp::base::os::GetFileVersion;
using gp::base::os::GetKnownFolder;
using gp::base::os::GetModulePath;
using gp::base::os::JoinPath;
using gp::contracts::ipc::EngineStatus;
using gp::contracts::ipc::SharedStateV1;
using gp::services::injector::FindShellExplorerPid;
using gp::services::injector::InjectLoader;
using gp::services::injector::InjectOptions;
using gp::services::injector::IsEngineLoaded;

std::wstring MakeUniqueToken()
{
    GUID guid = {};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    std::wstring formatted = gp::base::core::FormatGuid(guid);
    std::erase(formatted, L'{');
    std::erase(formatted, L'}');
    std::erase(formatted, L'-');
    return formatted;
}

class ScopedTempDirectory
{
  public:
    ScopedTempDirectory()
    {
        wchar_t tempRoot[MAX_PATH] = {};
        const DWORD len = ::GetTempPathW(MAX_PATH, tempRoot);
        EXPECT_GT(len, 0U);
        m_path = JoinPath(std::wstring_view(tempRoot, len), L"GlassPill.InjectorTest." + MakeUniqueToken());
        EXPECT_TRUE(EnsureDirectory(m_path).Ok());
    }

    ~ScopedTempDirectory() noexcept
    {
        if (!m_path.empty())
        {
            std::error_code ec;
            std::filesystem::remove_all(m_path, ec);
        }
    }

    [[nodiscard]] const std::wstring& Path() const noexcept
    {
        return m_path;
    }

  private:
    std::wstring m_path;
};

TEST(InjectorTest, FindShellExplorerPidDoesNotCrash)
{
    const auto pidRes = FindShellExplorerPid();
    if (pidRes.Ok())
    {
        EXPECT_GT(pidRes.Value(), 0U);
    }
    else
    {
        EXPECT_TRUE(FAILED(pidRes.Error()));
    }
}

TEST(InjectorTest, IsEngineLoadedEvaluatesPidAndStatus)
{
    SharedStateV1 state = {};
    EXPECT_FALSE(IsEngineLoaded(state, 0U));
    EXPECT_FALSE(IsEngineLoaded(state, 4242U));

    state.engine.enginePid = 4242U;
    state.engine.status = EngineStatus::NotLoaded;
    EXPECT_FALSE(IsEngineLoaded(state, 4242U));

    constexpr std::array<EngineStatus, 6U> kLoadedStatuses = {
        EngineStatus::Starting, EngineStatus::Running,  EngineStatus::Degraded,
        EngineStatus::SafeMode, EngineStatus::Stopping, EngineStatus::Faulted,
    };
    for (const EngineStatus status : kLoadedStatuses)
    {
        state.engine.status = status;
        EXPECT_TRUE(IsEngineLoaded(state, 4242U));
        EXPECT_FALSE(IsEngineLoaded(state, 9999U));
        EXPECT_FALSE(IsEngineLoaded(state, 0U));
    }

    // 即使共享状态中 enginePid 为 0 且状态非 NotLoaded，传入无效 PID 0 也必须判定为未加载。
    state.engine.enginePid = 0U;
    state.engine.status = EngineStatus::Running;
    EXPECT_FALSE(IsEngineLoaded(state, 0U));
}

TEST(InjectorTest, InjectOptionsUsesExpectedDefaults)
{
    const InjectOptions defaults;
    EXPECT_TRUE(defaults.loaderPath.empty());
    EXPECT_EQ(defaults.retries, 3U);
    EXPECT_EQ(defaults.retryDelayMs, 1000U);
}

TEST(InjectorTest, InjectLoaderRejectsInvalidParameters)
{
    InjectOptions options;
    options.retries = 0U;
    options.retryDelayMs = 0U;

    EXPECT_EQ(InjectLoader(0U, options), E_INVALIDARG);
    EXPECT_EQ(InjectLoader(1234U, options), E_INVALIDARG);

    options.loaderPath = L"C:\\GlassPill\\GlassLoader.dll";
    EXPECT_EQ(InjectLoader(0U, options), E_INVALIDARG);
}

TEST(InjectorTest, InjectLoaderRejectsMissingFileAndDirectory)
{
    ScopedTempDirectory tempDir;
    ASSERT_FALSE(tempDir.Path().empty());

    InjectOptions options;
    options.retries = 0U;
    options.retryDelayMs = 0U;

    options.loaderPath = JoinPath(tempDir.Path(), L"missing_loader.dll");
    EXPECT_EQ(InjectLoader(1234U, options), HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));

    options.loaderPath = JoinPath(tempDir.Path(), L"nonexistent_dir", L"missing_loader.dll");
    EXPECT_EQ(InjectLoader(1234U, options), HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND));

    options.loaderPath = tempDir.Path();
    EXPECT_EQ(InjectLoader(1234U, options), HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
}

TEST(InjectorTest, InjectLoaderRejectsFileWithoutVersionResource)
{
    ScopedTempDirectory tempDir;
    ASSERT_FALSE(tempDir.Path().empty());

    const std::wstring dummyPath = JoinPath(tempDir.Path(), L"not_a_pe.dll");
    {
        std::ofstream file(std::filesystem::path(dummyPath), std::ios::binary);
        ASSERT_TRUE(file.is_open());
        file << "plain text without version resource";
    }

    InjectOptions options;
    options.loaderPath = dummyPath;
    options.retries = 0U;
    options.retryDelayMs = 0U;

    const HRESULT hr = InjectLoader(1234U, options);
    EXPECT_TRUE(FAILED(hr));
    EXPECT_NE(hr, E_INVALIDARG);
    EXPECT_NE(hr, HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
    EXPECT_NE(hr, HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
}

TEST(InjectorTest, RejectsLoaderBeingRewrittenBeforeConnecting)
{
    ScopedTempDirectory tempDir;
    InjectOptions options;
    options.loaderPath = JoinPath(tempDir.Path(), L"GlassLoader.dll");
    const auto path = GetModulePath(nullptr);
    ASSERT_TRUE(path.Ok());
    ASSERT_TRUE(::CopyFileW(path.Value().c_str(), options.loaderPath.c_str(), TRUE));
    const auto writer = ::CreateFileW(options.loaderPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(writer, INVALID_HANDLE_VALUE);
    EXPECT_EQ(InjectLoader(1234U, options), HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION));
    EXPECT_TRUE(::CloseHandle(writer));
    EXPECT_TRUE(::DeleteFileW(options.loaderPath.c_str()));
}

TEST(InjectorTest, InjectLoaderRejectsVersionMismatch)
{
    const auto selfPathRes = GetModulePath(nullptr);
    ASSERT_TRUE(selfPathRes.Ok());
    const auto selfVersionRes = GetFileVersion(selfPathRes.Value());
    ASSERT_TRUE(selfVersionRes.Ok());

    const auto sysDirRes = GetKnownFolder(FOLDERID_System);
    ASSERT_TRUE(sysDirRes.Ok());
    const std::wstring kernel32Path = JoinPath(sysDirRes.Value(), L"kernel32.dll");
    const auto kernel32VersionRes = GetFileVersion(kernel32Path);
    ASSERT_TRUE(kernel32VersionRes.Ok());
    ASSERT_NE(selfVersionRes.Value(), kernel32VersionRes.Value());

    InjectOptions options;
    options.loaderPath = kernel32Path;
    options.retries = 0U;
    options.retryDelayMs = 0U;

    EXPECT_EQ(InjectLoader(1234U, options), HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
}

} // namespace
