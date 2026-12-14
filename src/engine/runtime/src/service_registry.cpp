#include <gp/engine/runtime/service_registry.h>

#include <algorithm>
#include <utility>

namespace gp::engine::runtime
{

ServiceRegistry::~ServiceRegistry() noexcept
{
    Clear();
}

ServiceRegistry::ServiceRegistry(ServiceRegistry&& other) noexcept
    : m_entries(std::move(other.m_entries)), m_lookup(std::move(other.m_lookup))
{
    other.m_entries.clear();
    other.m_lookup.clear();
}

ServiceRegistry& ServiceRegistry::operator=(ServiceRegistry&& other) noexcept
{
    if (this != &other)
    {
        Clear();
        m_entries = std::move(other.m_entries);
        m_lookup = std::move(other.m_lookup);
        other.m_entries.clear();
        other.m_lookup.clear();
    }
    return *this;
}

void ServiceRegistry::Clear() noexcept
{
    m_lookup.clear();

    // 先从容器摘除再释放引用，确保服务析构期间重入查询不会命中半析构对象，且严格满足注册逆序析构
    while (!m_entries.empty())
    {
        std::shared_ptr<void> current = std::move(m_entries.back().instance);
        m_entries.pop_back();
        current.reset();
    }
}

void ServiceRegistry::RegisterRaw(std::type_index type, std::shared_ptr<void> instance)
{
    void* const rawPtr = instance.get();

    std::shared_ptr<void> replaced;
    const auto existing = std::find_if(m_entries.begin(), m_entries.end(),
                                       [&type](const ServiceEntry& item) { return item.type == type; });
    if (existing != m_entries.end())
    {
        replaced = std::move(existing->instance);
        m_entries.erase(existing);
    }

    m_entries.push_back(ServiceEntry{type, std::move(instance)});
    try
    {
        m_lookup[type] = rawPtr;
    }
    catch (...)
    {
        m_entries.pop_back();
        throw;
    }

    replaced.reset();
}

void* ServiceRegistry::GetRaw(std::type_index type) const noexcept
{
    const auto it = m_lookup.find(type);
    return (it != m_lookup.end()) ? it->second : nullptr;
}

} // namespace gp::engine::runtime
