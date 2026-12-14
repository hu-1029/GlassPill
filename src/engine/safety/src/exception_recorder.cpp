#include <gp/base/core/error.h>
#include <gp/base/log/ring_buffer.h>
#include <gp/base/os/module.h>
#include <gp/base/os/paths.h>
#include <gp/contracts/ids/ids.h>
#include <gp/engine/safety/exception_recorder.h>

#include "exception_info.h"

#include <wil/resource.h>

#include <array>
#include <format>
#include <memory>
#include <psapi.h>
#include <string>

namespace gp::engine::safety
{
namespace
{
struct Event
{
    detail::ExceptionInfo info;
    DWORD threadId;
    ULONGLONG ticks;
    FILETIME time;
};

// 仅保护发布、撤销和固定大小的队列操作。VEH 遇到重入、竞争或队列满直接放弃。
SRWLOCK g_lock = SRWLOCK_INIT;

struct Recorder
{
    uintptr_t baseAddress = 0;
    DWORD imageSize = 0;
    std::wstring directory;
    wil::unique_handle wake;
    wil::unique_handle thread;
    wil::unique_hmodule keepAlive;
    void* handler = nullptr;

    std::array<Event, 64> queue{};
    size_t head = 0;
    size_t count = 0;
    bool stopping = false;

    // 仅写线程访问。表满时限流，避免异常风暴耗尽内存或磁盘。
    struct Recent
    {
        uintptr_t address;
        ULONGLONG ticks;
    };
    std::array<Recent, 256> recent{};

    bool ShouldWrite(const Event& event) noexcept
    {
        Recent* available = nullptr;
        for (auto& entry : recent)
        {
            if (!entry.address || event.ticks - entry.ticks >= 60000ULL)
            {
                available = &entry;
            }
            else if (entry.address == event.info.address)
            {
                return false;
            }
        }
        if (!available)
        {
            return false;
        }
        *available = {event.info.address, event.ticks};
        return true;
    }

    void Write(const Event& event) const noexcept
    {
        try
        {
            const auto lines = base::log::SnapshotRecent();
            const auto offset = event.info.address - baseAddress;
            auto report = std::format("code=0x{:08X} address=0x{:X} moduleBase=0x{:X} offset=0x{:X} threadId={}\r\n",
                                      event.info.code, event.info.address, baseAddress, offset, event.threadId);
            for (const auto& line : lines)
            {
                report.append(line).append("\r\n");
            }
            const uint64_t stamp = (static_cast<uint64_t>(event.time.dwHighDateTime) << 32) | event.time.dwLowDateTime;
            const auto name = std::format(L"engine-{}-{}-{:X}.txt", stamp, ::GetCurrentProcessId(), offset);
            const auto folder = base::os::EnsureDirectory(directory);
            if (folder.Failed())
            {
                return;
            }
            const auto path = base::os::JoinPath(folder.Value(), name);
            wil::unique_hfile file(::CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
                                                 FILE_ATTRIBUTE_NORMAL, nullptr));
            if (file && report.size() <= MAXDWORD)
            {
                DWORD written = 0;
                ::WriteFile(file.get(), report.data(), static_cast<DWORD>(report.size()), &written, nullptr);
            }
        }
        catch (...)
        {
            // 诊断失败不能让后台线程终止进程。
        }
    }

    void Drain() noexcept
    {
        ::WaitForSingleObject(wake.get(), INFINITE);
        for (;;)
        {
            ::AcquireSRWLockExclusive(&g_lock);
            if (count == 0)
            {
                const bool done = stopping;
                ::ReleaseSRWLockExclusive(&g_lock);
                if (done)
                {
                    return;
                }
                ::WaitForSingleObject(wake.get(), INFINITE);
                continue;
            }
            const auto event = queue[head];
            head = (head + 1) % queue.size();
            --count;
            ::ReleaseSRWLockExclusive(&g_lock);

            if (ShouldWrite(event))
            {
                Write(event);
            }
        }
    }
};

// 生命周期由引擎线程串行管理。写线程持有所有权，卸载时先摘除指针再通知退出。
Recorder* g_recorder = nullptr;

DWORD WINAPI RunWriter(void* context) noexcept
{
    std::unique_ptr<Recorder> recorder(static_cast<Recorder*>(context));
    recorder->Drain();
    const auto module = recorder->keepAlive.release();
    recorder.reset();
    if (module)
    {
        ::FreeLibraryAndExitThread(module, 0);
    }
    return 0;
}

LONG CALLBACK OnException(EXCEPTION_POINTERS* pointers) noexcept
{
    if (pointers && pointers->ExceptionRecord)
    {
        detail::NotifyException(detail::CopyException(*pointers->ExceptionRecord));
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
} // namespace

void detail::NotifyException(ExceptionInfo info) noexcept
{
    if (!::TryAcquireSRWLockExclusive(&g_lock))
    {
        return;
    }
    auto* state = g_recorder;
    if (state && info.address >= state->baseAddress && info.address - state->baseAddress < state->imageSize &&
        state->count < state->queue.size())
    {
        auto& event = state->queue[(state->head + state->count) % state->queue.size()];
        event.info = info;
        event.threadId = ::GetCurrentThreadId();
        event.ticks = ::GetTickCount64();
        ::GetSystemTimeAsFileTime(&event.time);
        ++state->count;
        ::SetEvent(state->wake.get());
    }
    ::ReleaseSRWLockExclusive(&g_lock);
}

HRESULT InstallExceptionRecorder(HMODULE ourModule) noexcept
{
    const auto local = base::os::GetKnownFolder(FOLDERID_LocalAppData);
    if (local.Failed())
    {
        return local.Error();
    }
    return InstallExceptionRecorder(
        ourModule, base::os::JoinPath(local.Value(), contracts::ids::kAppDataFolder, contracts::ids::kCrashFolder));
}

HRESULT InstallExceptionRecorder(HMODULE ourModule, std::wstring_view directory) noexcept
{
    if (!ourModule || directory.empty())
    {
        return E_INVALIDARG;
    }
    if (g_recorder)
    {
        return S_FALSE;
    }
    MODULEINFO image{};
    if (!::GetModuleInformation(::GetCurrentProcess(), ourModule, &image, sizeof(image)))
    {
        return base::core::HResultFromLastError();
    }
    try
    {
        auto state = std::make_unique<Recorder>();
        state->baseAddress = reinterpret_cast<uintptr_t>(image.lpBaseOfDll);
        state->imageSize = image.SizeOfImage;
        state->directory = directory;
        state->wake.reset(::CreateEventW(nullptr, FALSE, FALSE, nullptr));
        if (!state->wake)
        {
            return base::core::HResultFromLastError();
        }
        // 磁盘阻塞时卸载方只做限时等待，最后一个 DLL 引用由写线程自己释放。
        const auto self = base::os::GetCurrentModule();
        if (self != ::GetModuleHandleW(nullptr) &&
            !::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(self),
                                  state->keepAlive.put()))
        {
            return base::core::HResultFromLastError();
        }
        state->handler = ::AddVectoredExceptionHandler(0, OnException);
        if (!state->handler)
        {
            return E_FAIL;
        }
        state->thread.reset(::CreateThread(nullptr, 0, RunWriter, state.get(), 0, nullptr));
        if (!state->thread)
        {
            const HRESULT hr = base::core::HResultFromLastError();
            ::RemoveVectoredExceptionHandler(state->handler);
            return hr;
        }
        ::AcquireSRWLockExclusive(&g_lock);
        g_recorder = state.release();
        ::ReleaseSRWLockExclusive(&g_lock);
        return S_OK;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

void UninstallExceptionRecorder() noexcept
{
    ::AcquireSRWLockExclusive(&g_lock);
    auto* state = g_recorder;
    g_recorder = nullptr;
    ::ReleaseSRWLockExclusive(&g_lock);
    if (!state)
    {
        return;
    }
    ::RemoveVectoredExceptionHandler(state->handler);
    auto thread = std::move(state->thread);
    ::AcquireSRWLockExclusive(&g_lock);
    state->stopping = true;
    ::SetEvent(state->wake.get());
    ::ReleaseSRWLockExclusive(&g_lock);
    ::WaitForSingleObject(thread.get(), 1000U);
}
} // namespace gp::engine::safety
