#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>
#include <gp/base/os/module.h>
#include <gp/engine/safety/exception_recorder.h>
#include <gp/engine/safety/guarded_call.h>

#include <gtest/gtest.h>
#include <wil/result.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <objbase.h>
#include <stdexcept>

namespace
{
using namespace gp::engine::safety;
namespace fs = std::filesystem;

// 防止优化器在编译期消除测试所需的真实访存指令。
volatile int* volatile g_null = nullptr;

__declspec(noinline) void Fault()
{
    *g_null = 1;
}

TEST(GuardedCallTest, ReturnsSuccessAndPreservesHresult)
{
    int calls = 0;
    EXPECT_EQ(S_OK, GuardedCall("void", [&] { ++calls; }));
    EXPECT_EQ(1, calls);
    EXPECT_EQ(S_FALSE, GuardedCall("false", [] { return S_FALSE; }));
    EXPECT_EQ(E_ACCESSDENIED, GuardedCall("failed", [] { return E_ACCESSDENIED; }));
}

TEST(GuardedCallTest, TranslatesCppExceptions)
{
    EXPECT_EQ(E_UNEXPECTED, GuardedCall("runtime", [] { throw std::runtime_error("test"); }));
    EXPECT_EQ(E_OUTOFMEMORY, GuardedCall("memory", [] { throw std::bad_alloc{}; }));
    EXPECT_EQ(E_INVALIDARG, GuardedCall("wil", [] { THROW_HR(E_INVALIDARG); }));
}

TEST(GuardedCallTest, IsolatesAccessViolation)
{
    EXPECT_EQ(HRESULT_FROM_NT(static_cast<HRESULT>(EXCEPTION_ACCESS_VIOLATION)), GuardedCall("fault", Fault));
    EXPECT_EQ(S_OK, GuardedCall("next", [] {}));
}

void SimulateStackOverflow()
{
    ::RaiseException(EXCEPTION_STACK_OVERFLOW, 0, 0, nullptr);
}

// 不耗尽真实线程栈，仅验证外部宿主仍能收到该异常码。
__declspec(noinline) bool ReachesHost()
{
    __try
    {
        (void)GuardedCall("overflow", SimulateStackOverflow);
        return false;
    }
    __except (GetExceptionCode() == EXCEPTION_STACK_OVERFLOW ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return true;
    }
}

TEST(GuardedCallTest, PropagatesStackOverflow)
{
    EXPECT_TRUE(ReachesHost());
}

class RecorderTest : public testing::Test
{
  protected:
    void SetUp() override
    {
        GUID guid{};
        ASSERT_EQ(S_OK, ::CoCreateGuid(&guid));
        const auto id = gp::base::core::FormatGuid(guid);
        ASSERT_FALSE(id.empty());
        const auto directory = fs::temp_directory_path() / id;
        ASSERT_TRUE(fs::create_directory(directory));
        m_directory = directory;
        gp::base::log::LogConfig config;
        config.directory = m_directory.wstring();
        config.fileBaseName = L"safety";
        config.debuggerOutput = false;
        gp::base::log::InitializeLogging(config);
    }

    void TearDown() override
    {
        UninstallExceptionRecorder();
        gp::base::log::ShutdownLogging();
        std::error_code ec;
        if (!m_directory.empty())
        {
            fs::remove_all(m_directory, ec);
        }
    }

    std::vector<std::string> Reports() const
    {
        std::vector<std::string> reports;
        for (const auto& file : fs::directory_iterator(m_directory))
        {
            if (file.path().extension() == L".txt" && file.path().filename().wstring().starts_with(L"engine-"))
            {
                std::ifstream input(file.path(), std::ios::binary);
                reports.emplace_back(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
            }
        }
        return reports;
    }

    fs::path m_directory;
};

TEST_F(RecorderTest, RecordsOnceWithThreadOffsetAndRecentLog)
{
    const auto module = gp::base::os::GetCurrentModule();
    ASSERT_EQ(S_OK, InstallExceptionRecorder(module, m_directory.native()));
    EXPECT_EQ(S_FALSE, InstallExceptionRecorder(module, m_directory.native()));
    GP_LOG_INFO("test", "before-fault-marker");
    EXPECT_TRUE(FAILED(GuardedCall("local", Fault)));
    EXPECT_TRUE(FAILED(GuardedCall("local", Fault)));
    UninstallExceptionRecorder();

    const auto reports = Reports();
    ASSERT_EQ(1U, reports.size());
    const auto& report = reports.front();
    EXPECT_NE(std::string::npos, report.find("code=0xC0000005"));
    EXPECT_NE(std::string::npos, report.find("address=0x"));
    EXPECT_NE(std::string::npos, report.find("offset=0x"));
    EXPECT_NE(std::string::npos, report.find("threadId=" + std::to_string(::GetCurrentThreadId())));
    EXPECT_NE(std::string::npos, report.find("before-fault-marker"));
    const auto lines = gp::base::log::SnapshotRecent();
    ASSERT_FALSE(lines.empty());
    EXPECT_NE(std::string::npos, lines.back().find("module="));
    EXPECT_NE(std::string::npos, lines.back().find("code=0xC0000005"));
}

TEST_F(RecorderTest, RejectsForeignAddresses)
{
    ASSERT_EQ(S_OK, InstallExceptionRecorder(::GetModuleHandleW(L"kernel32.dll"), m_directory.native()));
    EXPECT_TRUE(FAILED(GuardedCall("foreign", Fault)));
    UninstallExceptionRecorder();
    EXPECT_TRUE(Reports().empty());
}

__declspec(noinline) bool HandleDirectly()
{
    __try
    {
        Fault();
        return false;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return true;
    }
}

TEST_F(RecorderTest, VehObservesWithoutConsumingException)
{
    ASSERT_EQ(S_OK, InstallExceptionRecorder(gp::base::os::GetCurrentModule(), m_directory.native()));
    EXPECT_TRUE(HandleDirectly());
    UninstallExceptionRecorder();
    EXPECT_EQ(1U, Reports().size());
}

TEST_F(RecorderTest, CppLogIncludesOriginalExceptionMetadata)
{
    EXPECT_EQ(E_UNEXPECTED, GuardedCall("runtime", [] { throw std::runtime_error("test"); }));
    const auto lines = gp::base::log::SnapshotRecent();
    ASSERT_FALSE(lines.empty());
    EXPECT_NE(std::string::npos, lines.back().find("code=0xE06D7363"));
    EXPECT_NE(std::string::npos, lines.back().find("module="));
    EXPECT_NE(std::string::npos, lines.back().find("+0x"));
}
} // namespace
