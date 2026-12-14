#include <gp/engine/hook/call_guard.h>

#include <forward_list>
#include <string>

namespace gp::engine::hook
{
namespace
{
// 功能组名随模块驻留。即使线程已跳入入口、尚未递增计数，迟到的 Scope 也不会解引用已释放的节点。
// 写方由事务锁串行化，发布后名称和链指针不再修改，重复装卸复用同一节点。
struct Counter
{
    std::string name;
    Counter* next;
    CallGuard guard;

    Counter(std::string_view group, Counter* previous) : name(group), next(previous) {}
};

std::atomic<Counter*> g_head{nullptr};

CallGuard* Find(std::string_view group) noexcept
{
    for (auto* node = g_head.load(std::memory_order_acquire); node; node = node->next)
    {
        if (node->name == group)
        {
            return &node->guard;
        }
    }
    return nullptr;
}
} // namespace

void CallGuard::Prepare(std::string_view group)
{
    if (!Find(group))
    {
        static std::forward_list<Counter> counters;
        auto& node = counters.emplace_front(group, g_head.load(std::memory_order_relaxed));
        g_head.store(&node, std::memory_order_release);
    }
}

CallGuard::Scope::Scope(std::string_view group) noexcept : m_guard(Find(group))
{
    if (m_guard)
    {
        m_guard->m_count.fetch_add(1);
    }
}

CallGuard::Scope::~Scope() noexcept
{
    if (m_guard)
    {
        m_guard->m_count.fetch_sub(1);
    }
}

uint32_t CallGuard::ActiveCount(std::string_view group) noexcept
{
    const auto* guard = Find(group);
    return guard ? guard->m_count.load() : 0;
}
} // namespace gp::engine::hook
