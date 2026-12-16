#include "event_loop.h"

#include <gp/base/log/log.h>

#include <algorithm>
#include <utility>

namespace gp::apps::host
{

void HostEventLoop::SetWaitEntries(std::vector<WaitEntry> entries)
{
    m_entries = std::move(entries);
}

void HostEventLoop::SetDeadline(ULONGLONG deadline, std::function<void()> callback)
{
    m_deadline = deadline;
    m_onTimeout = std::move(callback);
}

void HostEventLoop::RequestQuit(int exitCode) noexcept
{
    ::PostQuitMessage(exitCode);
}

int HostEventLoop::Run() noexcept
try
{
    constexpr size_t kMaxWaitHandles = MAXIMUM_WAIT_OBJECTS - 1U;
    std::vector<HANDLE> handles;
    std::vector<size_t> entryIndices;

    while (true)
    {
        // 进入等待前必须排空已入队的窗口消息，避免 MsgWaitForMultipleObjectsEx 漏掉先到消息。
        MSG msg = {};
        while (::PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE) != FALSE)
        {
            if (msg.message == WM_QUIT)
            {
                return static_cast<int>(msg.wParam);
            }
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }

        handles.clear();
        entryIndices.clear();
        for (size_t i = 0U; i < m_entries.size() && handles.size() < kMaxWaitHandles; ++i)
        {
            if (m_entries[i].handle != nullptr)
            {
                handles.push_back(m_entries[i].handle);
                entryIndices.push_back(i);
            }
        }

        const DWORD count = static_cast<DWORD>(handles.size());
        const HANDLE* handlePtr = handles.empty() ? nullptr : handles.data();
        DWORD timeout = INFINITE;
        if (m_onTimeout)
        {
            const auto now = ::GetTickCount64();
            timeout = now >= m_deadline ? 0U : static_cast<DWORD>(std::min<ULONGLONG>(m_deadline - now, INFINITE - 1U));
        }
        const DWORD waitResult =
            ::MsgWaitForMultipleObjectsEx(count, handlePtr, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);

        if (waitResult == WAIT_TIMEOUT)
        {
            if (m_onTimeout && ::GetTickCount64() >= m_deadline)
            {
                auto callback = std::exchange(m_onTimeout, nullptr);
                callback();
            }
            continue;
        }

        if (waitResult == WAIT_OBJECT_0 + count)
        {
            continue;
        }

        if (waitResult >= WAIT_OBJECT_0 && waitResult < WAIT_OBJECT_0 + count)
        {
            const size_t entryIndex = entryIndices[static_cast<size_t>(waitResult - WAIT_OBJECT_0)];
            if (entryIndex < m_entries.size() && m_entries[entryIndex].onSignaled)
            {
                // 拷贝回调后再执行，允许回调内部安全调用 SetWaitEntries 更新等待列表。
                auto callback = m_entries[entryIndex].onSignaled;
                callback();
            }
            continue;
        }

        if (waitResult >= WAIT_ABANDONED_0 && waitResult < WAIT_ABANDONED_0 + count)
        {
            const size_t entryIndex = entryIndices[static_cast<size_t>(waitResult - WAIT_ABANDONED_0)];
            GP_LOG_WARN("host", "wait handle at index {} was abandoned", entryIndex);
            if (entryIndex < m_entries.size() && m_entries[entryIndex].onSignaled)
            {
                auto callback = m_entries[entryIndex].onSignaled;
                callback();
            }
            continue;
        }

        if (waitResult == WAIT_FAILED)
        {
            GP_LOG_ERROR("host", "MsgWaitForMultipleObjectsEx failed: lastError={}", ::GetLastError());
            return 1;
        }
    }
}
catch (...)
{
    GP_LOG_ERROR("host", "unhandled exception in host event loop");
    return 1;
}

} // namespace gp::apps::host
