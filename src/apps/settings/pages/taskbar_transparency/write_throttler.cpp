#include "write_throttler.h"

#include <utility>

namespace gp::apps::settings
{

WriteThrottler::WriteThrottler(std::chrono::milliseconds interval, std::function<void()> onFlush) noexcept
    : m_interval(interval.count() < 0 ? std::chrono::milliseconds(0) : interval), m_onFlush(std::move(onFlush))
{
}

bool WriteThrottler::Trigger(TimePoint now)
{
    if (!m_hasCommitted || (now - m_lastCommit) >= m_interval)
    {
        m_pending = false;
        m_hasCommitted = true;
        m_lastCommit = now;
        if (m_onFlush)
        {
            m_onFlush();
        }
        return true;
    }

    m_pending = true;
    return false;
}

bool WriteThrottler::Trigger()
{
    return Trigger(Clock::now());
}

bool WriteThrottler::Tick(TimePoint now)
{
    if (!m_pending)
    {
        return false;
    }
    if (m_hasCommitted && (now - m_lastCommit) < m_interval)
    {
        return false;
    }

    m_pending = false;
    m_hasCommitted = true;
    m_lastCommit = now;
    if (m_onFlush)
    {
        m_onFlush();
    }
    return true;
}

bool WriteThrottler::Tick()
{
    return Tick(Clock::now());
}

bool WriteThrottler::Flush(TimePoint now)
{
    if (!m_pending)
    {
        return false;
    }

    m_pending = false;
    m_hasCommitted = true;
    m_lastCommit = now;
    if (m_onFlush)
    {
        m_onFlush();
    }
    return true;
}

bool WriteThrottler::Flush()
{
    return Flush(Clock::now());
}

} // namespace gp::apps::settings
