#include <gp/base/core/strings.h>
#include <gp/base/core/win32.h>
#include <gp/base/log/log.h>
#include <gp/base/log/ring_buffer.h>
#include <gp/base/os/paths.h>

#include <wil/resource.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <mutex>
#include <process.h>
#include <string>
#include <utility>
#include <vector>

namespace gp::base::log
{

namespace
{

constexpr uint32_t kDefaultQueueCapacity = 4096U;
constexpr DWORD kShutdownWaitMs = 1000U;
constexpr auto kFlushWaitDuration = std::chrono::milliseconds(500);

const char* LevelToText(LogLevel level) noexcept
{
    switch (level)
    {
    case LogLevel::Trace:
        return "TRACE";
    case LogLevel::Debug:
        return "DEBUG";
    case LogLevel::Info:
        return "INFO ";
    case LogLevel::Warn:
        return "WARN ";
    case LogLevel::Error:
        return "ERROR";
    case LogLevel::Fatal:
        return "FATAL";
    case LogLevel::Off:
    default:
        return "OFF  ";
    }
}

class SrwExclusiveLock
{
  public:
    explicit SrwExclusiveLock(SRWLOCK& lock) noexcept : m_lock(lock)
    {
        ::AcquireSRWLockExclusive(&m_lock);
    }

    ~SrwExclusiveLock() noexcept
    {
        ::ReleaseSRWLockExclusive(&m_lock);
    }

    SrwExclusiveLock(const SrwExclusiveLock&) = delete;
    SrwExclusiveLock& operator=(const SrwExclusiveLock&) = delete;

  private:
    SRWLOCK& m_lock;
};

class RecentRingBuffer
{
  public:
    void Clear() noexcept
    {
        const SrwExclusiveLock guard(m_lock);
        for (auto& slot : m_entries)
        {
            slot.clear();
        }
        m_head = 0U;
        m_count = 0U;
    }

    // 临界区内仅执行 std::move，不进行堆分配
    void PushMoved(std::string&& line) noexcept
    {
        const SrwExclusiveLock guard(m_lock);
        if (m_count < kRecentLogCapacity)
        {
            const size_t idx = (m_head + m_count) % kRecentLogCapacity;
            m_entries[idx] = std::move(line);
            ++m_count;
        }
        else
        {
            m_entries[m_head] = std::move(line);
            m_head = (m_head + 1U) % kRecentLogCapacity;
        }
    }

    [[nodiscard]] std::vector<std::string> Snapshot() noexcept
    {
        try
        {
            std::vector<std::string> out;
            const SrwExclusiveLock guard(m_lock);
            out.reserve(m_count);
            for (size_t i = 0U; i < m_count; ++i)
            {
                const size_t idx = (m_head + i) % kRecentLogCapacity;
                out.push_back(m_entries[idx]);
            }
            return out;
        }
        catch (...)
        {
            return {};
        }
    }

  private:
    SRWLOCK m_lock = SRWLOCK_INIT;
    std::array<std::string, kRecentLogCapacity> m_entries;
    size_t m_head = 0U;
    size_t m_count = 0U;
};

struct LoggerState
{
    std::wstring directory;
    std::wstring fileBaseName;
    uint32_t maxFileBytes = 2U * 1024U * 1024U;
    uint32_t maxFiles = 5U;
    bool debuggerOutput = false;

    std::mutex queueMutex;
    std::condition_variable queueCv;
    std::condition_variable flushCv;
    std::vector<std::string> queue;
    size_t queueCapacity = kDefaultQueueCapacity;
    size_t queueHead = 0U;
    size_t queueTail = 0U;
    size_t queueSize = 0U;
    uint64_t pendingDropped = 0U;
    uint64_t enqueueSeq = 0U;
    uint64_t flushedSeq = 0U;
    bool flushRequested = false;
    bool stopping = false;
    bool workerExited = false;

    wil::unique_handle fileHandle;
    uint64_t currentFileBytes = 0U;
    std::string writeBuffer;

    [[nodiscard]] std::wstring MakeLogFilePath(uint32_t index) const
    {
        if (index == 0U)
        {
            return gp::base::os::JoinPath(directory, fileBaseName + L".log");
        }
        return gp::base::os::JoinPath(directory, fileBaseName + L"." + std::to_wstring(index) + L".log");
    }

    bool OpenActiveFile(DWORD creationDisposition) noexcept
    {
        try
        {
            const std::wstring activePath = MakeLogFilePath(0U);
            const HANDLE raw =
                ::CreateFileW(activePath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              creationDisposition, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (raw == INVALID_HANDLE_VALUE)
            {
                return false;
            }
            fileHandle.reset(raw);

            LARGE_INTEGER endPos = {};
            const LARGE_INTEGER zero = {};
            if (::SetFilePointerEx(fileHandle.get(), zero, &endPos, FILE_END) != FALSE && endPos.QuadPart >= 0)
            {
                currentFileBytes = static_cast<uint64_t>(endPos.QuadPart);
            }
            else
            {
                currentFileBytes = 0U;
            }
            return true;
        }
        catch (...)
        {
            fileHandle.reset();
            currentFileBytes = 0U;
            return false;
        }
    }

    void FlushWriteBuffer() noexcept
    {
        if (writeBuffer.empty() || !fileHandle.is_valid())
        {
            writeBuffer.clear();
            return;
        }

        const char* data = writeBuffer.data();
        size_t remaining = writeBuffer.size();
        while (remaining > 0U)
        {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(remaining, 1024U * 1024U));
            DWORD written = 0;
            if (::WriteFile(fileHandle.get(), data, chunk, &written, nullptr) == FALSE || written == 0)
            {
                break;
            }
            data += written;
            remaining -= static_cast<size_t>(written);
        }
        writeBuffer.clear();
    }

    void RollFiles() noexcept
    {
        fileHandle.reset();
        currentFileBytes = 0U;

        try
        {
            if (maxFiles <= 1U)
            {
                (void)OpenActiveFile(CREATE_ALWAYS);
                return;
            }

            const std::wstring oldestPath = MakeLogFilePath(maxFiles - 1U);
            ::DeleteFileW(oldestPath.c_str());

            for (uint32_t i = maxFiles - 1U; i > 1U; --i)
            {
                const std::wstring src = MakeLogFilePath(i - 1U);
                const std::wstring dst = MakeLogFilePath(i);
                ::MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING);
            }

            const std::wstring activePath = MakeLogFilePath(0U);
            const std::wstring firstBackup = MakeLogFilePath(1U);
            ::MoveFileExW(activePath.c_str(), firstBackup.c_str(), MOVEFILE_REPLACE_EXISTING);

            (void)OpenActiveFile(CREATE_ALWAYS);
        }
        catch (...)
        {
            fileHandle.reset();
            currentFileBytes = 0U;
        }
    }

    void WriteBatch(std::vector<std::string>& batch, uint64_t dropped) noexcept
    {
        try
        {
            writeBuffer.clear();
            for (size_t i = 0U; i < batch.size(); ++i)
            {
                std::string& line = batch[i];
                if (i == 0U && dropped > 0U)
                {
                    line.append(" (dropped ");
                    line.append(std::to_string(dropped));
                    line.append(" messages)");
                }

                if (debuggerOutput)
                {
                    const std::wstring wideLine = gp::base::core::Utf8ToWide(line + "\n");
                    if (!wideLine.empty())
                    {
                        ::OutputDebugStringW(wideLine.c_str());
                    }
                }

                const uint64_t entryBytes = static_cast<uint64_t>(line.size()) + 1U;
                if (maxFileBytes > 0U && currentFileBytes > 0U && currentFileBytes + entryBytes > maxFileBytes)
                {
                    FlushWriteBuffer();
                    RollFiles();
                }

                writeBuffer.append(line);
                writeBuffer.push_back('\n');
                currentFileBytes += entryBytes;
            }
            FlushWriteBuffer();
        }
        catch (...)
        {
            writeBuffer.clear();
        }
    }
};

unsigned __stdcall WorkerThreadProc(void* rawParam) noexcept
{
    std::unique_ptr<std::shared_ptr<LoggerState>> holder(static_cast<std::shared_ptr<LoggerState>*>(rawParam));
    if (!holder || !(*holder))
    {
        return 0U;
    }

    const std::shared_ptr<LoggerState> state = *holder;
    holder.reset();

    try
    {
        std::vector<std::string> localBatch;
        while (true)
        {
            localBatch.clear();
            uint64_t dropped = 0U;
            uint64_t batchMaxSeq = 0U;
            bool needFileFlush = false;
            bool shouldExit = false;

            {
                std::unique_lock<std::mutex> lock(state->queueMutex);
                state->queueCv.wait(lock, [&]() noexcept {
                    if (state->stopping || state->flushRequested)
                    {
                        return true;
                    }
                    return state->queueSize > 0U;
                });

                if (state->queueSize > 0U)
                {
                    localBatch.reserve(state->queueSize);
                    while (state->queueSize > 0U)
                    {
                        localBatch.push_back(std::move(state->queue[state->queueHead]));
                        state->queueHead = (state->queueHead + 1U) % state->queueCapacity;
                        --state->queueSize;
                    }
                    dropped = std::exchange(state->pendingDropped, 0U);
                }

                batchMaxSeq = state->enqueueSeq;
                needFileFlush = std::exchange(state->flushRequested, false);
                shouldExit = state->stopping && state->queueSize == 0U;
            }

            if (!localBatch.empty())
            {
                state->WriteBatch(localBatch, dropped);
            }

            if ((needFileFlush || shouldExit) && state->fileHandle.is_valid())
            {
                ::FlushFileBuffers(state->fileHandle.get());
            }

            {
                std::lock_guard<std::mutex> lock(state->queueMutex);
                if (batchMaxSeq > state->flushedSeq)
                {
                    state->flushedSeq = batchMaxSeq;
                }
                if (shouldExit && state->queueSize == 0U)
                {
                    state->workerExited = true;
                    state->flushCv.notify_all();
                    break;
                }
                if (needFileFlush || state->queueSize == 0U)
                {
                    state->flushCv.notify_all();
                }
            }
        }
    }
    catch (...)
    {
    }

    state->fileHandle.reset();
    return 0U;
}

std::string FormatLogLine(LogLevel level, std::string_view tag, std::string_view message)
{
    SYSTEMTIME st = {};
    ::GetLocalTime(&st);
    const DWORD tid = ::GetCurrentThreadId();

    char header[96] = {};
    const int headerLen = ::_snprintf_s(header, _TRUNCATE, "%04u-%02u-%02u %02u:%02u:%02u.%03u [%s] [tid %lu] ",
                                        static_cast<unsigned>(st.wYear), static_cast<unsigned>(st.wMonth),
                                        static_cast<unsigned>(st.wDay), static_cast<unsigned>(st.wHour),
                                        static_cast<unsigned>(st.wMinute), static_cast<unsigned>(st.wSecond),
                                        static_cast<unsigned>(st.wMilliseconds), LevelToText(level), tid);

    std::string line;
    const size_t safeHeaderLen = (headerLen > 0) ? static_cast<size_t>(headerLen) : 0U;
    line.reserve(safeHeaderLen + tag.size() + message.size() + 4U);
    line.append(header, safeHeaderLen);
    line.push_back('[');
    line.append(tag);
    line.append("] ");
    line.append(message);
    return line;
}

std::mutex g_lifecycleMutex;
SRWLOCK g_stateLock = SRWLOCK_INIT;
std::shared_ptr<LoggerState> g_state;
wil::unique_handle g_workerThread;
std::atomic<bool> g_enabled{false};
std::atomic<uint8_t> g_minLevel{static_cast<uint8_t>(LogLevel::Info)};
RecentRingBuffer g_recentRing;

std::shared_ptr<LoggerState> AcquireState() noexcept
{
    const SrwExclusiveLock guard(g_stateLock);
    return g_state;
}

void ShutdownLocked() noexcept
{
    g_enabled.store(false, std::memory_order_release);

    std::shared_ptr<LoggerState> oldState;
    {
        const SrwExclusiveLock guard(g_stateLock);
        oldState = std::move(g_state);
    }

    wil::unique_handle worker = std::move(g_workerThread);
    if (oldState)
    {
        {
            std::lock_guard<std::mutex> lock(oldState->queueMutex);
            oldState->stopping = true;
        }
        oldState->queueCv.notify_all();
    }

    if (worker.is_valid())
    {
        ::WaitForSingleObject(worker.get(), kShutdownWaitMs);
        worker.reset();
    }
}

} // namespace

void InitializeLogging(const LogConfig& config) noexcept
{
    try
    {
        std::lock_guard<std::mutex> lifecycleGuard(g_lifecycleMutex);
        ShutdownLocked();
        g_recentRing.Clear();
        g_minLevel.store(static_cast<uint8_t>(config.minLevel), std::memory_order_relaxed);

        if (config.directory.empty() || config.fileBaseName.empty())
        {
            return;
        }

        const auto dirRes = gp::base::os::EnsureDirectory(config.directory);
        if (dirRes.Failed())
        {
            return;
        }

        auto state = std::make_shared<LoggerState>();
        state->directory = dirRes.Value();
        state->fileBaseName = config.fileBaseName;
        state->maxFileBytes = config.maxFileBytes;
        state->maxFiles = std::max<uint32_t>(config.maxFiles, 1U);
        state->debuggerOutput = config.debuggerOutput;
        state->queueCapacity = std::max<size_t>(static_cast<size_t>(config.queueCapacity), 1U);
        state->queue.resize(state->queueCapacity);

        if (!state->OpenActiveFile(OPEN_ALWAYS))
        {
            return;
        }

        auto threadArg = std::make_unique<std::shared_ptr<LoggerState>>(state);
        const uintptr_t rawThread = ::_beginthreadex(nullptr, 0U, &WorkerThreadProc, threadArg.get(), 0U, nullptr);
        if (rawThread == 0U)
        {
            state->fileHandle.reset();
            return;
        }
        threadArg.release();

        {
            const SrwExclusiveLock guard(g_stateLock);
            g_state = std::move(state);
        }
        g_workerThread.reset(reinterpret_cast<HANDLE>(rawThread));
        g_enabled.store(true, std::memory_order_release);
    }
    catch (...)
    {
        g_enabled.store(false, std::memory_order_release);
    }
}

void ShutdownLogging() noexcept
{
    try
    {
        std::lock_guard<std::mutex> lifecycleGuard(g_lifecycleMutex);
        ShutdownLocked();
    }
    catch (...)
    {
    }
}

void SetMinLevel(LogLevel minLevel) noexcept
{
    g_minLevel.store(static_cast<uint8_t>(minLevel), std::memory_order_relaxed);
}

bool ShouldLog(LogLevel level) noexcept
{
    if (!g_enabled.load(std::memory_order_acquire))
    {
        return false;
    }
    const uint8_t minVal = g_minLevel.load(std::memory_order_relaxed);
    if (minVal >= static_cast<uint8_t>(LogLevel::Off))
    {
        return false;
    }
    return static_cast<uint8_t>(level) >= minVal;
}

void FlushSync() noexcept
{
    const std::shared_ptr<LoggerState> state = AcquireState();
    if (!state)
    {
        return;
    }

    try
    {
        std::unique_lock<std::mutex> lock(state->queueMutex);
        if (state->stopping || state->workerExited)
        {
            return;
        }
        const uint64_t targetSeq = state->enqueueSeq;
        state->flushRequested = true;
        state->queueCv.notify_one();
        state->flushCv.wait_for(lock, kFlushWaitDuration, [&]() noexcept {
            return state->workerExited || (state->flushedSeq >= targetSeq && !state->flushRequested);
        });
    }
    catch (...)
    {
    }
}

std::vector<std::string> SnapshotRecent() noexcept
{
    return g_recentRing.Snapshot();
}

namespace detail
{

void EnqueueMessage(LogLevel level, std::string_view tag, std::string message) noexcept
{
    const std::shared_ptr<LoggerState> state = AcquireState();
    if (!state)
    {
        return;
    }

    try
    {
        std::string line = FormatLogLine(level, tag, message);
        std::string ringCopy = line;

        g_recentRing.PushMoved(std::move(ringCopy));

        bool shouldNotify = false;
        {
            std::lock_guard<std::mutex> lock(state->queueMutex);
            if (state->stopping)
            {
                return;
            }

            if (state->queueSize == state->queueCapacity)
            {
                state->queueHead = (state->queueHead + 1U) % state->queueCapacity;
                --state->queueSize;
                ++state->pendingDropped;
            }

            state->queue[state->queueTail] = std::move(line);
            state->queueTail = (state->queueTail + 1U) % state->queueCapacity;
            ++state->queueSize;
            ++state->enqueueSeq;
            shouldNotify = (state->queueSize == 1U || state->queueSize >= (state->queueCapacity / 4U));
        }

        if (shouldNotify)
        {
            state->queueCv.notify_one();
        }
    }
    catch (...)
    {
    }
}

} // namespace detail

} // namespace gp::base::log
