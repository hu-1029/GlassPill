#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/log/log.h>
#include <gp/base/log/ring_buffer.h>
#include <gp/base/os/paths.h>

#include <gtest/gtest.h>

#include <charconv>
#include <filesystem>
#include <fstream>
#include <objbase.h>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace
{

using gp::base::core::FormatGuid;
using gp::base::core::MakeScopeExit;
using gp::base::core::WideToUtf8;
using gp::base::log::FlushSync;
using gp::base::log::InitializeLogging;
using gp::base::log::kRecentLogCapacity;
using gp::base::log::LogConfig;
using gp::base::log::LogLevel;
using gp::base::log::SetMinLevel;
using gp::base::log::ShutdownLogging;
using gp::base::log::SnapshotRecent;
using gp::base::os::JoinPath;

std::wstring MakeTempLogDirectory()
{
    std::error_code ec;
    const std::filesystem::path tempRoot = std::filesystem::temp_directory_path(ec);
    EXPECT_FALSE(ec);

    GUID guid = {};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    return JoinPath(tempRoot.wstring(), L"GlassPill.LogTest." + FormatGuid(guid));
}

std::string ReadAllBytes(const std::wstring& path)
{
    std::ifstream ifs(std::filesystem::path(path), std::ios::binary);
    if (!ifs)
    {
        return {};
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

std::vector<std::string> ReadAllLines(const std::wstring& path)
{
    std::vector<std::string> lines;
    std::ifstream ifs(std::filesystem::path(path), std::ios::binary);
    std::string line;
    while (std::getline(ifs, line))
    {
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }
        lines.push_back(std::move(line));
    }
    return lines;
}

TEST(LogTest, LevelFilteringAndZeroCostShortCircuit)
{
    const std::wstring logDir = MakeTempLogDirectory();
    const auto cleanup = MakeScopeExit([&]() noexcept {
        ShutdownLogging();
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(logDir), ec);
    });

    LogConfig cfg;
    cfg.directory = logDir;
    cfg.fileBaseName = L"filter";
    cfg.minLevel = LogLevel::Warn;
    cfg.debuggerOutput = false;
    InitializeLogging(cfg);

    int sideEffect = 0;
    auto computeArg = [&]() noexcept -> int {
        ++sideEffect;
        return 42;
    };

    // 低于 Warn 的级别不求值参数且不写入
    GP_LOG_TRACE("filter", "trace {}", computeArg());
    GP_LOG_DEBUG("filter", "debug {}", computeArg());
    GP_LOG_INFO("filter", "info {}", computeArg());
    EXPECT_EQ(sideEffect, 0);

    GP_LOG_WARN("filter", "warn {}", computeArg());
    GP_LOG_ERROR("filter", "error {}", computeArg());
    EXPECT_EQ(sideEffect, 2);

    // 动态调低级别后 Debug 开始生效
    SetMinLevel(LogLevel::Debug);
    GP_LOG_DEBUG("filter", "debug enabled");

    // 设为 Off 后全部屏蔽
    SetMinLevel(LogLevel::Off);
    GP_LOG_ERROR("filter", "suppressed error {}", computeArg());
    EXPECT_EQ(sideEffect, 2);

    ShutdownLogging();

    const auto lines = ReadAllLines(JoinPath(logDir, L"filter.log"));
    ASSERT_EQ(lines.size(), 3U);
    EXPECT_NE(lines[0].find("[WARN ]"), std::string::npos);
    EXPECT_NE(lines[1].find("[ERROR]"), std::string::npos);
    EXPECT_NE(lines[2].find("[DEBUG]"), std::string::npos);
}

TEST(LogTest, FormatLayoutAndUtf8WideStringFormatting)
{
    const std::wstring logDir = MakeTempLogDirectory();
    const auto cleanup = MakeScopeExit([&]() noexcept {
        ShutdownLogging();
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(logDir), ec);
    });

    LogConfig cfg;
    cfg.directory = logDir;
    cfg.fileBaseName = L"format";
    cfg.minLevel = LogLevel::Info;
    cfg.debuggerOutput = false;
    InitializeLogging(cfg);

    const std::wstring zhWide = L"\u900f\u660e\u4efb\u52a1\u680f";
    const std::string zhUtf8 = WideToUtf8(zhWide);
    GP_LOG_INFO("hook", "install group '{}' ok ({} hooks)", std::wstring_view(zhWide), 3);
    GP_LOG_INFO("ui", "owned wstring={}", zhWide);

    ShutdownLogging();

    const std::wstring logPath = JoinPath(logDir, L"format.log");
    const std::string rawBytes = ReadAllBytes(logPath);
    // 确认无 UTF-8 BOM
    ASSERT_GE(rawBytes.size(), 3U);
    EXPECT_FALSE(static_cast<unsigned char>(rawBytes[0]) == 0xEFU && static_cast<unsigned char>(rawBytes[1]) == 0xBBU &&
                 static_cast<unsigned char>(rawBytes[2]) == 0xBFU);

    const auto lines = ReadAllLines(logPath);
    ASSERT_EQ(lines.size(), 2U);

    const std::regex kPattern(R"(^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{3} \[INFO \] \[tid \d+\] \[hook\] .+$)");
    EXPECT_TRUE(std::regex_match(lines[0], kPattern)) << "Actual line: " << lines[0];
    EXPECT_NE(lines[0].find(zhUtf8), std::string::npos);
    EXPECT_NE(lines[0].find("(3 hooks)"), std::string::npos);
    EXPECT_NE(lines[1].find("[ui] owned wstring=" + zhUtf8), std::string::npos);
}

TEST(LogTest, RollingRespectsMaxFileBytesAndMaxFiles)
{
    const std::wstring logDir = MakeTempLogDirectory();
    const auto cleanup = MakeScopeExit([&]() noexcept {
        ShutdownLogging();
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(logDir), ec);
    });

    constexpr uint32_t kMaxFiles = 3U;
    LogConfig cfg;
    cfg.directory = logDir;
    cfg.fileBaseName = L"roll";
    cfg.minLevel = LogLevel::Info;
    cfg.maxFileBytes = 4096U;
    cfg.maxFiles = kMaxFiles;
    cfg.debuggerOutput = false;
    InitializeLogging(cfg);

    const std::string payload(80U, 'X');
    for (int i = 0; i < 250; ++i)
    {
        GP_LOG_INFO("roll", "seq={} data={}", i, payload);
    }

    ShutdownLogging();

    uint32_t fileCount = 0U;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(logDir)))
    {
        if (entry.is_regular_file())
        {
            ++fileCount;
        }
    }

    EXPECT_GT(fileCount, 1U);
    EXPECT_LE(fileCount, kMaxFiles);
    EXPECT_TRUE(std::filesystem::exists(std::filesystem::path(JoinPath(logDir, L"roll.log"))));
    EXPECT_TRUE(std::filesystem::exists(std::filesystem::path(JoinPath(logDir, L"roll.1.log"))));
}

TEST(LogTest, ConcurrentEightThreadsExactAccounting)
{
    const std::wstring logDir = MakeTempLogDirectory();
    const auto cleanup = MakeScopeExit([&]() noexcept {
        ShutdownLogging();
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(logDir), ec);
    });

    constexpr int kThreadCount = 8;
    constexpr int kPerThread = 10000;
    constexpr uint64_t kExpectedTotal = static_cast<uint64_t>(kThreadCount) * static_cast<uint64_t>(kPerThread);

    LogConfig cfg;
    cfg.directory = logDir;
    cfg.fileBaseName = L"stress";
    cfg.minLevel = LogLevel::Info;
    cfg.maxFileBytes = 32U * 1024U * 1024U;
    cfg.maxFiles = 5U;
    cfg.queueCapacity = 1024U;
    cfg.debuggerOutput = false;
    InitializeLogging(cfg);

    std::vector<std::thread> threads;
    threads.reserve(kThreadCount);
    for (int t = 0; t < kThreadCount; ++t)
    {
        threads.emplace_back([t]() {
            for (int i = 0; i < kPerThread; ++i)
            {
                GP_LOG_INFO("stress", "t={} i={}", t, i);
            }
        });
    }
    for (auto& th : threads)
    {
        th.join();
    }

    ShutdownLogging();

    const auto lines = ReadAllLines(JoinPath(logDir, L"stress.log"));
    uint64_t droppedSum = 0U;
    constexpr std::string_view kDropPrefix = "(dropped ";
    for (const auto& line : lines)
    {
        const size_t pos = line.find(kDropPrefix);
        if (pos != std::string::npos)
        {
            const size_t numStart = pos + kDropPrefix.size();
            uint64_t dropped = 0U;
            const auto res = std::from_chars(line.data() + numStart, line.data() + line.size(), dropped);
            ASSERT_EQ(res.ec, std::errc{});
            droppedSum += dropped;
        }
    }

    EXPECT_EQ(static_cast<uint64_t>(lines.size()) + droppedSum, kExpectedTotal);
}

TEST(LogTest, FlushSyncMakesContentImmediatelyReadable)
{
    const std::wstring logDir = MakeTempLogDirectory();
    const auto cleanup = MakeScopeExit([&]() noexcept {
        ShutdownLogging();
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(logDir), ec);
    });

    LogConfig cfg;
    cfg.directory = logDir;
    cfg.fileBaseName = L"flush";
    cfg.minLevel = LogLevel::Info;
    cfg.debuggerOutput = false;
    InitializeLogging(cfg);

    GP_LOG_INFO("flush", "immediate_marker_12345");
    FlushSync();

    // 未调用 ShutdownLogging，直接读取文件应可见刚刷盘的日志
    const std::string content = ReadAllBytes(JoinPath(logDir, L"flush.log"));
    EXPECT_NE(content.find("immediate_marker_12345"), std::string::npos);
}

TEST(LogTest, RingBufferRetainsLatest256EntriesInOrder)
{
    const std::wstring logDir = MakeTempLogDirectory();
    const auto cleanup = MakeScopeExit([&]() noexcept {
        ShutdownLogging();
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(logDir), ec);
    });

    LogConfig cfg;
    cfg.directory = logDir;
    cfg.fileBaseName = L"ring";
    cfg.minLevel = LogLevel::Info;
    cfg.debuggerOutput = false;
    InitializeLogging(cfg);

    constexpr int kTotalWrites = 400;
    for (int i = 0; i < kTotalWrites; ++i)
    {
        GP_LOG_INFO("ring", "entry#{}", i);
    }

    const auto recent = SnapshotRecent();
    ASSERT_EQ(recent.size(), kRecentLogCapacity);

    const int firstExpected = kTotalWrites - static_cast<int>(kRecentLogCapacity);
    EXPECT_NE(recent.front().find("entry#" + std::to_string(firstExpected)), std::string::npos);
    EXPECT_NE(recent.back().find("entry#" + std::to_string(kTotalWrites - 1)), std::string::npos);
}

TEST(LogTest, FailedInitializationDegradesToNoOpAndShutdownIsIdempotent)
{
    const std::wstring tempDir = MakeTempLogDirectory();
    const auto cleanup = MakeScopeExit([&]() noexcept {
        ShutdownLogging();
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(tempDir), ec);
    });

    std::error_code ec;
    ASSERT_TRUE(std::filesystem::create_directories(std::filesystem::path(tempDir), ec));
    const std::wstring blockingFile = JoinPath(tempDir, L"not_a_dir");
    {
        std::ofstream ofs(std::filesystem::path(blockingFile), std::ios::binary);
        ofs << "block";
    }

    // 把 directory 指向普通文件，初始化应安静降级为空操作，绝不崩溃或抛异常
    LogConfig badCfg;
    badCfg.directory = blockingFile;
    badCfg.fileBaseName = L"bad";
    badCfg.minLevel = LogLevel::Trace;
    badCfg.debuggerOutput = false;
    InitializeLogging(badCfg);

    GP_LOG_ERROR("bad", "this should be a silent no-op");
    FlushSync();
    EXPECT_TRUE(SnapshotRecent().empty());

    // 多次 ShutdownLogging 幂等安全
    ShutdownLogging();
    ShutdownLogging();
}

} // namespace
