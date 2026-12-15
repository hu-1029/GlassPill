#include <gp/base/core/scope.h>
#include <gp/base/os/process.h>

#include "process_name_cache.h"

#include <string_view>
#include <unordered_map>

namespace gp::engine::shell::detail
{

namespace
{

constexpr ULONGLONG kValidEntryTtlMs = 30000ULL;
constexpr ULONGLONG kEmptyEntryTtlMs = 5000ULL;
constexpr size_t kMaxCacheEntries = 512U;

struct CacheEntry
{
    std::wstring name;
    ULONGLONG cachedAtTick = 0ULL;
};

struct ProcessNameCacheState
{
    SRWLOCK lock = SRWLOCK_INIT;
    std::unordered_map<DWORD, CacheEntry> entries;
};

ProcessNameCacheState& GetCacheState() noexcept
{
    static ProcessNameCacheState state;
    return state;
}

[[nodiscard]] bool IsEntryFresh(const CacheEntry& entry, ULONGLONG nowTick) noexcept
{
    const ULONGLONG ttl = entry.name.empty() ? kEmptyEntryTtlMs : kValidEntryTtlMs;
    return (nowTick - entry.cachedAtTick) < ttl;
}

[[nodiscard]] std::wstring ExtractFileName(std::wstring_view path)
{
    const size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring_view::npos)
    {
        return std::wstring(path);
    }
    return std::wstring(path.substr(pos + 1U));
}

} // namespace

std::wstring GetCachedProcessName(DWORD pid) noexcept
{
    if (pid == 0U)
    {
        return {};
    }

    try
    {
        ProcessNameCacheState& state = GetCacheState();
        const ULONGLONG nowTick = ::GetTickCount64();

        {
            ::AcquireSRWLockShared(&state.lock);
            const auto unlock = base::core::MakeScopeExit([&]() noexcept { ::ReleaseSRWLockShared(&state.lock); });

            if (const auto it = state.entries.find(pid); it != state.entries.end() && IsEntryFresh(it->second, nowTick))
            {
                return it->second.name;
            }
        }

        // 在锁外执行进程路径查询，避免阻塞其他线程的并发读取。
        std::wstring fileName;
        if (const auto imagePath = base::os::GetProcessImagePath(pid); imagePath.Ok())
        {
            fileName = ExtractFileName(imagePath.Value());
        }

        {
            ::AcquireSRWLockExclusive(&state.lock);
            const auto unlock = base::core::MakeScopeExit([&]() noexcept { ::ReleaseSRWLockExclusive(&state.lock); });

            // 限制长期运行时的缓存规模，优先淘汰过期条目。
            if (state.entries.size() >= kMaxCacheEntries)
            {
                const auto isExpired = [&](const auto& pair) noexcept { return !IsEntryFresh(pair.second, nowTick); };
                std::erase_if(state.entries, isExpired);
                if (state.entries.size() >= kMaxCacheEntries)
                {
                    state.entries.clear();
                }
            }

            state.entries.insert_or_assign(pid, CacheEntry{fileName, nowTick});
        }

        return fileName;
    }
    catch (...)
    {
        return {};
    }
}

} // namespace gp::engine::shell::detail
