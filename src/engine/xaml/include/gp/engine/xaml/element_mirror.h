#pragma once

#include <gp/base/core/noncopyable.h>
#include <gp/base/core/win32.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace gp::engine::xaml
{
namespace detail
{
struct ElementContext;
}

using ElementHandle = uint64_t;

struct ElementNode
{
    ElementHandle handle = 0;
    std::wstring type;
    std::wstring name;
    ElementHandle parent = 0;
    std::vector<ElementHandle> children;
    DWORD threadId = 0;
    // 诊断回调采集的只读匹配依据，规则写入不改变这份快照。
    std::unordered_map<std::wstring, std::wstring> properties;
    std::shared_ptr<detail::ElementContext> context;
    // XAML Island 宿主（若诊断树包含 DesktopWindowXamlSource），仅借用。
    HWND hostWindow = nullptr;
};

/// 所有查询都返回独立快照，不把受锁保护的指针或迭代器交给调用方。
class ElementMirror final : private base::core::NonMovable
{
  public:
    /// 以诊断关系为准维护父子链。省略索引时追加，重复上报保留子树。
    HRESULT OnAdd(ElementHandle parent, ElementNode node, std::optional<uint32_t> childIndex = {}) noexcept;
    /// 一次移除整棵子树，按后代优先返回移除的句柄。重复移除返回 S_FALSE。
    HRESULT OnRemove(ElementHandle handle, std::vector<ElementHandle>* removed = nullptr) noexcept;
    void Clear() noexcept;

    [[nodiscard]] std::optional<ElementNode> Find(ElementHandle handle) const;
    [[nodiscard]] std::vector<ElementHandle> Children(ElementHandle handle) const;
    /// 从直接父节点到根，省略尚未收到 Add 的节点。
    [[nodiscard]] std::vector<ElementHandle> Ancestors(ElementHandle handle) const;
    [[nodiscard]] std::vector<ElementHandle> Roots() const;

  private:
    mutable SRWLOCK m_lock = SRWLOCK_INIT;
    // 先到的子节点可以挂在占位项下，handle 为零的占位项不作为真实元素暴露。
    std::unordered_map<ElementHandle, ElementNode> m_nodes;
    std::vector<ElementHandle> m_roots;
};
} // namespace gp::engine::xaml
