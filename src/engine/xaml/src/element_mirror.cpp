#include <gp/base/core/scope.h>
#include <gp/engine/xaml/element_mirror.h>

#include <wil/result.h>

#include <algorithm>
#include <utility>

namespace gp::engine::xaml
{
HRESULT ElementMirror::OnAdd(ElementHandle parent, ElementNode node, std::optional<uint32_t> childIndex) noexcept
try
{
    const auto handle = node.handle;
    RETURN_HR_IF(E_INVALIDARG, !handle || parent == handle);
    ::AcquireSRWLockExclusive(&m_lock);
    GP_SCOPE_EXIT
    {
        ::ReleaseSRWLockExclusive(&m_lock);
    };

    // 新句柄不可能已拥有后代；只有补齐占位项和重新挂载才需要检查环。
    if (m_nodes.contains(handle))
    {
        for (auto ancestor = parent; ancestor;)
        {
            RETURN_HR_IF(E_INVALIDARG, ancestor == handle);
            const auto it = m_nodes.find(ancestor);
            if (it == m_nodes.end())
            {
                break;
            }
            ancestor = it->second.parent;
        }
    }

    auto& siblings = parent ? m_nodes[parent].children : m_roots;
    auto& current = m_nodes[handle];
    const bool sameParent = current.handle && current.parent == parent;
    if (!sameParent || childIndex)
    {
        // 同父重排先删除再插入，容量足够。跨父时先完成可能分配内存的插入，再断旧链。
        if (sameParent)
        {
            std::erase(siblings, handle);
        }
        const size_t index = childIndex ? std::min<size_t>(*childIndex, siblings.size()) : siblings.size();
        siblings.insert(siblings.begin() + static_cast<ptrdiff_t>(index), handle);
        if (current.handle && !sameParent)
        {
            std::erase(current.parent ? m_nodes.at(current.parent).children : m_roots, handle);
        }
    }
    node.parent = parent;
    node.children = std::move(current.children);
    current = std::move(node);
    return S_OK;
}
CATCH_RETURN()

HRESULT ElementMirror::OnRemove(ElementHandle handle, std::vector<ElementHandle>* removed) noexcept
try
{
    if (removed)
    {
        removed->clear();
    }
    ::AcquireSRWLockExclusive(&m_lock);
    GP_SCOPE_EXIT
    {
        ::ReleaseSRWLockExclusive(&m_lock);
    };
    const auto root = m_nodes.find(handle);
    if (root == m_nodes.end())
    {
        return S_FALSE;
    }

    // 先收集再删除。既避免深树递归耗尽栈，也避免分配失败留下半棵树。
    std::vector<ElementHandle> subtree{handle};
    for (size_t i = 0; i < subtree.size(); ++i)
    {
        const auto& children = m_nodes.at(subtree[i]).children;
        subtree.insert(subtree.end(), children.begin(), children.end());
    }
    const auto parent = root->second.parent;
    const bool placeholder = !root->second.handle;
    if (!placeholder)
    {
        std::erase(parent ? m_nodes.at(parent).children : m_roots, handle);
        if (parent && !m_nodes.at(parent).handle && m_nodes.at(parent).children.empty())
        {
            m_nodes.erase(parent);
        }
    }
    std::ranges::reverse(subtree);
    for (auto item : subtree)
    {
        m_nodes.erase(item);
    }
    if (removed)
    {
        if (placeholder)
        {
            subtree.pop_back();
        }
        *removed = std::move(subtree);
    }
    return S_OK;
}
CATCH_RETURN()

void ElementMirror::Clear() noexcept
{
    ::AcquireSRWLockExclusive(&m_lock);
    m_nodes.clear();
    m_roots.clear();
    ::ReleaseSRWLockExclusive(&m_lock);
}

std::optional<ElementNode> ElementMirror::Find(ElementHandle handle) const
{
    ::AcquireSRWLockShared(&m_lock);
    GP_SCOPE_EXIT
    {
        ::ReleaseSRWLockShared(&m_lock);
    };
    const auto it = m_nodes.find(handle);
    if (it == m_nodes.end() || !it->second.handle)
    {
        return std::nullopt;
    }
    return it->second;
}

std::vector<ElementHandle> ElementMirror::Children(ElementHandle handle) const
{
    ::AcquireSRWLockShared(&m_lock);
    GP_SCOPE_EXIT
    {
        ::ReleaseSRWLockShared(&m_lock);
    };
    const auto it = m_nodes.find(handle);
    return it == m_nodes.end() ? std::vector<ElementHandle>{} : it->second.children;
}

std::vector<ElementHandle> ElementMirror::Ancestors(ElementHandle handle) const
{
    ::AcquireSRWLockShared(&m_lock);
    GP_SCOPE_EXIT
    {
        ::ReleaseSRWLockShared(&m_lock);
    };
    std::vector<ElementHandle> ancestors;
    auto it = m_nodes.find(handle);
    while (it != m_nodes.end() && it->second.parent)
    {
        it = m_nodes.find(it->second.parent);
        if (it != m_nodes.end() && it->second.handle)
        {
            ancestors.push_back(it->first);
        }
    }
    return ancestors;
}

std::vector<ElementHandle> ElementMirror::Roots() const
{
    ::AcquireSRWLockShared(&m_lock);
    GP_SCOPE_EXIT
    {
        ::ReleaseSRWLockShared(&m_lock);
    };
    return m_roots;
}
} // namespace gp::engine::xaml
