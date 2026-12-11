#include <gp/base/core/scope.h>
#include <gp/base/core/strings.h>
#include <gp/base/os/paths.h>
#include <gp/base/pe/symbol_cache.h>
#include <gp/base/pe/symbol_request.h>

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <objbase.h>
#include <string>
#include <thread>
#include <vector>

namespace
{

using gp::base::core::FormatGuid;
using gp::base::core::MakeScopeExit;
using gp::base::os::EnsureDirectory;
using gp::base::os::JoinPath;
using gp::base::pe::AppendRequests;
using gp::base::pe::CacheLoadStatus;
using gp::base::pe::ClearRequests;
using gp::base::pe::ReadRequests;
using gp::base::pe::SymbolCache;
using gp::base::pe::SymbolRequest;

std::wstring MakeUniqueGuidString()
{
    GUID guid = {};
    EXPECT_TRUE(SUCCEEDED(::CoCreateGuid(&guid)));
    return FormatGuid(guid);
}

std::wstring MakeTempTestDirectory()
{
    wchar_t tempRoot[MAX_PATH + 1] = {};
    const DWORD len = ::GetTempPathW(MAX_PATH + 1U, tempRoot);
    EXPECT_GT(len, 0U);
    return JoinPath(std::wstring_view(tempRoot, len), L"GlassPill.Test." + MakeUniqueGuidString());
}

TEST(SymbolCacheTest, RoundTripCorruptionDetectionAndConcurrentSave)
{
    const std::wstring testDir = MakeTempTestDirectory();
    ASSERT_TRUE(EnsureDirectory(testDir).Ok());
    const auto cleanup = MakeScopeExit([&]() noexcept {
        std::error_code ec;
        std::filesystem::remove_all(testDir, ec);
    });

    const std::wstring cachePath = JoinPath(testDir, L"symbols-v1.cache");
    const std::wstring keyA = L"taskbar.view.dll|8664|5F3A2B1C|00A3C000|112233445566778899AABBCCDDEEFF001";
    const std::wstring keyB = L"twinui.pcshell.dll|8664|60112233|01200000|AABBCCDDEEFF001122334455667788991";

    // 1. 文件尚不存在时返回空缓存且状态为 FileNotFound
    CacheLoadStatus status = CacheLoadStatus::Ok;
    auto missing = SymbolCache::Load(cachePath, &status);
    EXPECT_TRUE(missing.Empty());
    EXPECT_EQ(status, CacheLoadStatus::FileNotFound);

    // 2. 插入、覆盖、删除模块与磁盘往返
    SymbolCache cache;
    ASSERT_TRUE(SUCCEEDED(cache.Insert(keyA, "CTaskBand::Update", 0x00012A40U)));
    ASSERT_TRUE(SUCCEEDED(cache.Insert(keyA, "CTaskBand::Update", 0x00012A80U))); // 覆盖旧值
    ASSERT_TRUE(SUCCEEDED(cache.Insert(keyA, "?InternalHelper@@YAHXZ", 0x00034000U)));
    ASSERT_TRUE(SUCCEEDED(cache.Insert(keyB, "CShellMenu::Show", 0x00098760U)));
    EXPECT_EQ(cache.Size(), 3U);

    ASSERT_TRUE(SUCCEEDED(cache.Save(cachePath)));

    std::string loadReason;
    const SymbolCache loaded = SymbolCache::Load(cachePath, &status, &loadReason);
    EXPECT_EQ(status, CacheLoadStatus::Ok);
    EXPECT_TRUE(loadReason.empty());
    EXPECT_EQ(loaded.Size(), 3U);
    EXPECT_EQ(loaded.Lookup(keyA, "CTaskBand::Update"), std::optional<uint32_t>{0x00012A80U});
    EXPECT_EQ(loaded.Lookup(keyA, "?InternalHelper@@YAHXZ"), std::optional<uint32_t>{0x00034000U});
    EXPECT_EQ(loaded.Lookup(keyB, "CShellMenu::Show"), std::optional<uint32_t>{0x00098760U});
    EXPECT_FALSE(loaded.Lookup(keyA, "NonExistent").has_value());

    SymbolCache mutableCopy = loaded;
    EXPECT_EQ(mutableCopy.RemoveModule(keyA), 2U);
    EXPECT_EQ(mutableCopy.Size(), 1U);
    EXPECT_FALSE(mutableCopy.Lookup(keyA, "CTaskBand::Update").has_value());

    // 3. 篡改文件中的 1 个字节导致 CRC32 不符：返回空缓存并报告 CrcMismatch 原因
    {
        std::string rawBytes;
        {
            std::ifstream in(std::filesystem::path(cachePath), std::ios::binary);
            rawBytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
        const size_t pos = rawBytes.find("00012A80");
        ASSERT_NE(pos, std::string::npos);
        rawBytes[pos + 7U] = '4'; // 改动一个十六进制字符

        {
            std::ofstream out(std::filesystem::path(cachePath), std::ios::binary | std::ios::trunc);
            out.write(rawBytes.data(), static_cast<std::streamsize>(rawBytes.size()));
        }

        CacheLoadStatus corruptStatus = CacheLoadStatus::Ok;
        std::string corruptReason;
        const SymbolCache corruptLoaded = SymbolCache::Load(cachePath, &corruptStatus, &corruptReason);
        EXPECT_TRUE(corruptLoaded.Empty());
        EXPECT_EQ(corruptStatus, CacheLoadStatus::CrcMismatch);
        EXPECT_EQ(corruptLoaded.LastLoadStatus(), CacheLoadStatus::CrcMismatch);
        EXPECT_FALSE(corruptReason.empty());
        EXPECT_FALSE(corruptLoaded.LastLoadError().empty());
    }

    // 4. 多线程使用命名互斥体并发保存：所有保存均成功且最终文件 CRC 完整无撕裂
    const std::wstring concurrentPath = JoinPath(testDir, L"concurrent.cache");
    const std::wstring mutexName = L"Local\\GlassPill.Test." + MakeUniqueGuidString();
    std::atomic<uint32_t> saveFailures{0U};

    std::vector<std::thread> workers;
    for (uint32_t tid = 0U; tid < 4U; ++tid)
    {
        workers.emplace_back([&, tid]() noexcept {
            for (uint32_t round = 0U; round < 25U; ++round)
            {
                SymbolCache local;
                const std::string sym = std::format("Worker{}_Sym{}", tid, round);
                (void)local.Insert(keyA, sym, 0x1000U + tid * 0x100U + round);
                if (FAILED(local.Save(concurrentPath, mutexName)))
                {
                    saveFailures.fetch_add(1U, std::memory_order_relaxed);
                }
            }
        });
    }
    for (auto& worker : workers)
    {
        worker.join();
    }

    EXPECT_EQ(saveFailures.load(), 0U);
    CacheLoadStatus finalStatus = CacheLoadStatus::IoError;
    const SymbolCache finalCache = SymbolCache::Load(concurrentPath, &finalStatus);
    EXPECT_EQ(finalStatus, CacheLoadStatus::Ok);
    EXPECT_EQ(finalCache.Size(), 1U);
}

TEST(SymbolRequestTest, AppendDeduplicatesAndClearResets)
{
    const std::wstring testDir = MakeTempTestDirectory();
    ASSERT_TRUE(EnsureDirectory(testDir).Ok());
    const auto cleanup = MakeScopeExit([&]() noexcept {
        std::error_code ec;
        std::filesystem::remove_all(testDir, ec);
    });

    const std::wstring reqPath = JoinPath(testDir, L"symbol-requests-v1.txt");
    const std::wstring mutexName = L"Local\\GlassPill.Test." + MakeUniqueGuidString();

    // 初始不存在时读取返回空列表，清空亦成功
    const auto initialRead = ReadRequests(reqPath, mutexName);
    ASSERT_TRUE(initialRead.Ok());
    EXPECT_TRUE(initialRead.Value().empty());
    EXPECT_TRUE(SUCCEEDED(ClearRequests(reqPath, mutexName)));

    const std::wstring modAUpper = L"C:\\Windows\\SystemApps\\Taskbar.View.dll";
    const std::wstring modALower = L"c:\\windows\\systemapps\\taskbar.view.dll";
    const std::wstring keyA = L"taskbar.view.dll|8664|11111111|00500000|AAAA1";

    const std::vector<SymbolRequest> batch1 = {
        {modAUpper, keyA, "FuncAlpha"},
        {modAUpper, keyA, "FuncBeta"},
        {modALower, keyA, "FuncAlpha"}, // 同批次路径大小写不同重复项，应自动去重
    };
    ASSERT_TRUE(SUCCEEDED(AppendRequests(reqPath, batch1, mutexName)));

    const std::vector<SymbolRequest> batch2 = {
        {modALower, keyA, "FuncBeta"},  // 与已有记录重复，应跳过
        {modAUpper, keyA, "FuncGamma"}, // 新增项
    };
    ASSERT_TRUE(SUCCEEDED(AppendRequests(reqPath, batch2, mutexName)));

    const auto afterAppend = ReadRequests(reqPath, mutexName);
    ASSERT_TRUE(afterAppend.Ok());
    ASSERT_EQ(afterAppend.Value().size(), 3U);
    EXPECT_EQ(afterAppend.Value()[0].symbolName, "FuncAlpha");
    EXPECT_EQ(afterAppend.Value()[1].symbolName, "FuncBeta");
    EXPECT_EQ(afterAppend.Value()[2].symbolName, "FuncGamma");

    ASSERT_TRUE(SUCCEEDED(ClearRequests(reqPath, mutexName)));
    const auto afterClear = ReadRequests(reqPath, mutexName);
    ASSERT_TRUE(afterClear.Ok());
    EXPECT_TRUE(afterClear.Value().empty());
}

} // namespace
