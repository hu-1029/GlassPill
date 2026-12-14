#include <gp/base/core/error.h>
#include <gp/base/core/scope.h>
#include <gp/base/log/log.h>
#include <gp/engine/runtime/engine_thread.h>
#include <gp/engine/safety/guarded_call.h>

#include <wil/resource.h>
#include <wil/result.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <map>
#include <objbase.h>
#include <process.h>
#include <utility>

namespace gp::engine::runtime
{
namespace
{
using Clock = std::chrono::steady_clock;
constexpr UINT kWake = WM_APP + 1;
constexpr DWORD kStartupTimeoutMs = 5000;
constexpr HRESULT kStopped = HRESULT_FROM_WIN32(ERROR_SHUTDOWN_IN_PROGRESS);
constexpr HRESULT kTimeout = HRESULT_FROM_WIN32(ERROR_TIMEOUT);
// 重启后旧的取消请求不能命中新一轮的定时器。
std::atomic<EngineThread::TimerId> g_nextTimer{1};

struct Completion
{
    wil::unique_handle done{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    std::atomic<bool> expired{false};
    HRESULT result = E_ABORT;

    void Finish(HRESULT hr) noexcept
    {
        result = hr;
        ::SetEvent(done.get());
    }
};

struct Work
{
    EngineThread::Task task;
    std::shared_ptr<Completion> completion;
};

using Queue = std::deque<Work>;
using Timers = std::map<std::pair<Clock::time_point, EngineThread::TimerId>, EngineThread::Task>;

void Discard(std::unique_ptr<Queue> queue) noexcept
{
    if (queue)
    {
        for (const auto& work : *queue)
        {
            if (work.completion)
            {
                work.completion->Finish(E_ABORT);
            }
        }
    }
}
} // namespace

// 每次启动独立持有线程状态。即使 Stop 超时或在任务中析构，引擎也不再访问外层对象。
struct EngineThread::State
{
    wil::unique_handle thread;
    wil::unique_handle ready{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    HRESULT startup = E_PENDING;
    Task onPumpExit;

    std::mutex mutex;
    HWND window = nullptr;
    DWORD threadId = 0;
    bool stopping = false;
    bool awake = false;
    std::unique_ptr<Queue> queue = std::make_unique<Queue>();
    std::unique_ptr<Timers> timers = std::make_unique<Timers>();
    PTP_TIMER timer = nullptr;

    HRESULT WakeLocked() noexcept
    {
        // awake 同时覆盖已投递唤醒消息和正在排队列两种情况。
        if (!awake)
        {
            if (!::PostMessageW(window, kWake, 0, 0))
            {
                const DWORD error = ::GetLastError();
                // 消息队列已满时，循环处理任意一条消息后就会重新检查任务。
                if (error != ERROR_NOT_ENOUGH_QUOTA)
                {
                    return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
                }
            }
            awake = true;
        }
        return S_OK;
    }

    HRESULT Enqueue(Work work) noexcept
    try
    {
        const std::lock_guard lock(mutex);
        if (stopping || !window)
        {
            return kStopped;
        }
        RETURN_IF_FAILED(WakeLocked());
        queue->push_back(std::move(work));
        return S_OK;
    }
    CATCH_RETURN()

    // 线程池只唤醒消息循环。由 STA 在出队时确认截止时间，保证此前仍可取消。
    static void CALLBACK OnTimer(PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER) noexcept
    {
        auto& self = *static_cast<State*>(context);
        const std::lock_guard lock(self.mutex);
        if (!self.stopping)
        {
            (void)self.WakeLocked();
        }
    }

    void ArmLocked() noexcept
    {
        if (!timers || timers->empty())
        {
            ::SetThreadpoolTimer(timer, nullptr, 0, 0);
            return;
        }
        using Tick = std::chrono::duration<int64_t, std::ratio<1, 10000000>>;
        const auto remaining = std::chrono::ceil<Tick>(timers->begin()->first.first - Clock::now());
        const auto ticks = static_cast<uint64_t>(-std::max<int64_t>(1, remaining.count()));
        FILETIME due{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
        ::SetThreadpoolTimer(timer, &due, 0, 0);
    }

    void Pump() noexcept
    {
        for (;;)
        {
            Work work;
            {
                const std::lock_guard lock(mutex);
                if (timers && !timers->empty() && timers->begin()->first.first <= Clock::now())
                {
                    work.task = std::move(timers->begin()->second);
                    timers->erase(timers->begin());
                }
                else if (queue && !queue->empty())
                {
                    work = std::move(queue->front());
                    queue->pop_front();
                }
                else if (stopping)
                {
                    return;
                }
                else
                {
                    // 同一把锁下检查队列、复位唤醒状态，避免在即将休眠时丢失投递。
                    awake = false;
                    ArmLocked();
                }
            }

            if (work.task)
            {
                if (!work.completion || !work.completion->expired.load())
                {
                    const HRESULT hr = safety::GuardedCall("runtime.task", work.task);
                    if (work.completion)
                    {
                        work.completion->Finish(hr);
                    }
                }
            }

            // 每个任务后让出一次消息处理机会，连续投递也不能饿死 COM 和系统事件。
            MSG message{};
            if (work.task)
            {
                if (!::PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
                {
                    continue;
                }
                if (message.message == WM_QUIT)
                {
                    return;
                }
            }
            else if (::GetMessageW(&message, nullptr, 0, 0) <= 0)
            {
                return;
            }
            if (message.hwnd != window || message.message != kWake)
            {
                ::TranslateMessage(&message);
                ::DispatchMessageW(&message);
            }
        }
    }

    void Run() noexcept
    {
        startup = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(startup))
        {
            ::SetEvent(ready.get());
            return;
        }
        GP_SCOPE_EXIT
        {
            ::CoUninitialize();
        };

        // 系统窗口类无需在宿主内注册全局类，调度消息只由最外层循环消费，避免嵌套泵重入任务。
        const HWND hwnd = ::CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
        if (!hwnd)
        {
            startup = base::core::HResultFromLastError();
            ::SetEvent(ready.get());
            return;
        }
        GP_SCOPE_EXIT
        {
            ::DestroyWindow(hwnd);
        };

        const auto wakeTimer = ::CreateThreadpoolTimer(OnTimer, this, nullptr);
        if (!wakeTimer)
        {
            startup = base::core::HResultFromLastError();
            ::SetEvent(ready.get());
            return;
        }
        {
            const std::lock_guard lock(mutex);
            timer = wakeTimer;
            window = hwnd;
            threadId = ::GetCurrentThreadId();
            startup = S_OK;
        }
        ::SetEvent(ready.get());
        Pump();
        if (onPumpExit)
        {
            (void)safety::GuardedCall("runtime.pump.exit", onPumpExit);
            onPumpExit = nullptr;
        }

        std::unique_ptr<Queue> abandoned;
        std::unique_ptr<Timers> pending;
        {
            const std::lock_guard lock(mutex);
            stopping = true;
            window = nullptr;
            threadId = 0;
            abandoned = std::move(queue);
            pending = std::move(timers);
            ::SetThreadpoolTimer(timer, nullptr, 0, 0);
            timer = nullptr;
        }
        ::WaitForThreadpoolTimerCallbacks(wakeTimer, TRUE);
        ::CloseThreadpoolTimer(wakeTimer);
        Discard(std::move(abandoned));
    }

    static unsigned __stdcall Entry(void* context) noexcept
    {
        const std::unique_ptr<std::shared_ptr<State>> owner(static_cast<std::shared_ptr<State>*>(context));
        (*owner)->Run();
        return 0;
    }
};

EngineThread::~EngineThread() noexcept
{
    (void)Stop(1000);
}

std::shared_ptr<EngineThread::State> EngineThread::Current() const noexcept
{
    const std::lock_guard lock(m_mutex);
    return m_state;
}

HRESULT EngineThread::Start() noexcept
{
    return StartWithExitHandler({});
}

HRESULT EngineThread::StartWithExitHandler(Task handler) noexcept
try
{
    const std::lock_guard lock(m_mutex);
    if (m_state && ::WaitForSingleObject(m_state->thread.get(), 0) != WAIT_OBJECT_0)
    {
        const std::lock_guard stateLock(m_state->mutex);
        return m_state->stopping ? kStopped : S_FALSE;
    }
    auto state = std::make_shared<State>();
    state->onPumpExit = std::move(handler);
    if (!state->ready)
    {
        return base::core::HResultFromLastError();
    }
    auto arg = std::make_unique<std::shared_ptr<State>>(state);
    const auto handle = ::_beginthreadex(nullptr, 0, State::Entry, arg.get(), 0, nullptr);
    if (!handle)
    {
        return E_FAIL;
    }
    arg.release();
    state->thread.reset(reinterpret_cast<HANDLE>(handle));
    m_state = state;
    if (::WaitForSingleObject(state->ready.get(), kStartupTimeoutMs) != WAIT_OBJECT_0)
    {
        const std::lock_guard stateLock(state->mutex);
        state->stopping = true;
        if (state->window)
        {
            (void)state->WakeLocked();
        }
        return kTimeout;
    }
    return state->startup;
}
CATCH_RETURN()

HRESULT EngineThread::Post(Task task) noexcept
{
    if (!task)
    {
        return E_INVALIDARG;
    }
    const auto state = Current();
    return state ? state->Enqueue({std::move(task), {}}) : kStopped;
}

EngineThread::TimerId EngineThread::PostDelayed(Task task, DWORD ms) noexcept
try
{
    const auto state = Current();
    if (!state || !task)
    {
        return kInvalidTimer;
    }
    const std::lock_guard lock(state->mutex);
    if (state->stopping || !state->window)
    {
        return kInvalidTimer;
    }
    const TimerId id = g_nextTimer.fetch_add(1);
    const auto deadline = Clock::now() + std::chrono::milliseconds(ms);
    const auto entry = state->timers->emplace(std::make_pair(deadline, id), std::move(task)).first;
    if (entry == state->timers->begin())
    {
        state->ArmLocked();
    }
    return id;
}
catch (...)
{
    return kInvalidTimer;
}

HRESULT EngineThread::Cancel(TimerId id) noexcept
{
    const auto state = Current();
    if (!state || id == kInvalidTimer)
    {
        return S_FALSE;
    }
    // 捕获对象的析构可能重新投递，必须在解锁后释放。
    Timers::node_type removed;
    const std::lock_guard lock(state->mutex);
    if (!state->timers)
    {
        return S_FALSE;
    }
    const auto it = std::find_if(state->timers->begin(), state->timers->end(),
                                 [id](const auto& entry) { return entry.first.second == id; });
    if (it == state->timers->end())
    {
        return S_FALSE;
    }
    removed = state->timers->extract(it);
    state->ArmLocked();
    return S_OK;
}

HRESULT EngineThread::InvokeSync(Task task, DWORD timeoutMs) noexcept
try
{
    if (!task)
    {
        return E_INVALIDARG;
    }
    const auto state = Current();
    if (!state)
    {
        return kStopped;
    }
    {
        std::unique_lock lock(state->mutex);
        if (state->stopping || !state->window)
        {
            return kStopped;
        }
        if (state->threadId == ::GetCurrentThreadId())
        {
            lock.unlock();
            return safety::GuardedCall("runtime.invoke", task);
        }
    }

    auto completion = std::make_shared<Completion>();
    if (!completion->done)
    {
        return base::core::HResultFromLastError();
    }
    RETURN_IF_FAILED(state->Enqueue({std::move(task), completion}));
    const DWORD wait = ::WaitForSingleObject(completion->done.get(), timeoutMs);
    if (wait == WAIT_OBJECT_0)
    {
        return completion->result;
    }
    completion->expired.store(true);
    return wait == WAIT_TIMEOUT ? kTimeout : base::core::HResultFromLastError();
}
CATCH_RETURN()

bool EngineThread::IsCurrentThread() const noexcept
{
    const auto state = Current();
    if (!state)
    {
        return false;
    }
    const std::lock_guard lock(state->mutex);
    return state->threadId == ::GetCurrentThreadId();
}

HWND EngineThread::MessageWindow() const noexcept
{
    const auto state = Current();
    if (!state)
    {
        return nullptr;
    }
    const std::lock_guard lock(state->mutex);
    return state->window;
}

HRESULT EngineThread::Stop(DWORD timeoutMs) noexcept
{
    const auto state = Current();
    if (!state)
    {
        return S_FALSE;
    }
    std::unique_ptr<Timers> pending;
    {
        const std::lock_guard lock(state->mutex);
        if (!state->stopping && state->window)
        {
            state->stopping = true;
            pending = std::move(state->timers);
            state->ArmLocked();
            (void)state->WakeLocked();
        }
        if (state->threadId == ::GetCurrentThreadId())
        {
            return S_FALSE;
        }
    }
    pending.reset();
    const DWORD wait = ::WaitForSingleObject(state->thread.get(), timeoutMs);
    if (wait == WAIT_OBJECT_0)
    {
        return S_OK;
    }
    if (wait != WAIT_TIMEOUT)
    {
        return base::core::HResultFromLastError();
    }

    std::unique_ptr<Queue> abandoned;
    {
        const std::lock_guard lock(state->mutex);
        abandoned = std::move(state->queue);
    }
    GP_LOG_WARN("runtime", "engine stop timed out after {} ms: discarding {} queued tasks", timeoutMs,
                abandoned ? abandoned->size() : 0U);
    Discard(std::move(abandoned));
    return kTimeout;
}
} // namespace gp::engine::runtime
