#include <gp/base/log/log.h>
#include <gp/engine/xaml/selector.h>

#include "selector_match.h"

#include <algorithm>

namespace gp::engine::xaml
{
namespace
{
class Parser
{
  public:
    explicit Parser(std::wstring_view text) : m_text(text) {}

    Selector Parse()
    {
        Selector selector;
        Spaces();
        bool child = false;
        do
        {
            auto& part = selector.parts.emplace_back();
            part.directChild = child;
            part.type = Take(L'*') ? L"*" : Identifier(true);
            if (Take(L'#'))
            {
                part.name = Identifier(false);
            }
            while (Take(L'['))
            {
                Spaces();
                auto key = Identifier(true);
                Spaces();
                Require(L'=', L"缺少等号");
                Spaces();
                auto value = Value();
                Spaces();
                Require(L']', L"缺少右方括号");
                part.filters.emplace_back(std::move(key), std::move(value));
            }

            const auto end = m_pos;
            Spaces();
            if (m_pos == m_text.size())
            {
                return selector;
            }
            child = Take(L'>');
            if (!child && end == m_pos)
            {
                FailAt(L"需要空格或子元素组合符");
            }
            Spaces();
        } while (true);
    }

  private:
    [[noreturn]] void FailAt(std::wstring_view message) const
    {
        throw SelectorError{m_pos, message};
    }

    wchar_t Peek() const noexcept
    {
        return m_pos == m_text.size() ? 0 : m_text[m_pos];
    }

    bool Take(wchar_t c) noexcept
    {
        if (Peek() != c)
        {
            return false;
        }
        ++m_pos;
        return true;
    }

    void Require(wchar_t c, std::wstring_view message)
    {
        if (!Take(c))
        {
            FailAt(message);
        }
    }

    bool Space() const noexcept
    {
        return Peek() == L' ' || Peek() == L'\t' || Peek() == L'\r' || Peek() == L'\n';
    }

    void Spaces() noexcept
    {
        while (Space())
        {
            ++m_pos;
        }
    }

    std::wstring Identifier(bool qualified)
    {
        const auto start = m_pos;
        do
        {
            const auto segment = m_pos;
            while (const auto c = Peek())
            {
                if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'_' || c >= 128 ||
                      (m_pos != segment && ((c >= L'0' && c <= L'9') || c == L'-'))))
                {
                    break;
                }
                ++m_pos;
            }
            if (segment == m_pos)
            {
                FailAt(L"需要标识符");
            }
        } while (qualified && Take(L'.'));
        return std::wstring(m_text.substr(start, m_pos - start));
    }

    std::wstring Value()
    {
        const auto quote = Peek();
        if (Take(L'"') || Take(L'\''))
        {
            const auto start = m_pos;
            while (Peek() && Peek() != quote)
            {
                ++m_pos;
            }
            const auto result = m_text.substr(start, m_pos - start);
            Require(quote, L"引号未闭合");
            return std::wstring(result);
        }
        const auto start = m_pos;
        while (Peek() && !Space() && Peek() != L']' && Peek() != L'[' && Peek() != L'=' && Peek() != L'>')
        {
            ++m_pos;
        }
        if (m_pos == start)
        {
            FailAt(L"需要属性值");
        }
        return std::wstring(m_text.substr(start, m_pos - start));
    }

    std::wstring_view m_text;
    size_t m_pos = 0;
};

bool MatchPart(const SelectorPart& part, const ElementNode& node)
{
    const std::wstring_view type = node.type;
    if (part.type != L"*" && part.type != type &&
        (part.type.find(L'.') != std::wstring::npos || type.substr(type.rfind(L'.') + 1) != part.type))
    {
        return false;
    }
    if (!part.name.empty() && part.name != node.name)
    {
        return false;
    }
    for (const auto& [key, value] : part.filters)
    {
        if (key == L"Name" || key == L"Type")
        {
            if (value != (key == L"Name" ? node.name : node.type))
            {
                return false;
            }
        }
        else
        {
            const auto it = node.properties.find(key);
            if (it == node.properties.end() || it->second != value)
            {
                return false;
            }
        }
    }
    return true;
}
} // namespace

gp::Result<Selector> ParseSelector(std::wstring_view text, SelectorError& error) noexcept
try
{
    error = {};
    return Parser(text).Parse();
}
catch (const SelectorError& detail)
{
    error = detail;
    return gp::Fail(E_INVALIDARG);
}
catch (...)
{
    return gp::Fail(E_OUTOFMEMORY);
}

gp::Result<Selector> ParseSelector(std::wstring_view text) noexcept
{
    SelectorError error;
    auto parsed = ParseSelector(text, error);
    if (!parsed)
    {
        GP_LOG_WARN("xaml", "Invalid selector at offset {}", error.position);
    }
    return parsed;
}

bool Matches(const Selector& selector, ElementHandle handle, const ElementMirror& mirror)
{
    if (selector.parts.empty())
    {
        return false;
    }
    const auto leaf = mirror.Find(handle);
    return leaf && detail::MatchesNode(selector, *leaf, mirror);
}

bool detail::MatchesNode(const Selector& selector, const ElementNode& leaf, const ElementMirror& mirror)
{
    const auto& parts = selector.parts;
    if (parts.empty() || !MatchPart(parts.back(), leaf))
    {
        return false;
    }

    // 自底向上保留所有可行的前缀，避免最近的同名祖先不符合后续 '>' 时漏掉更远的匹配。
    if (parts.size() == 1)
    {
        return true;
    }
    // 全为直接父子关系时只有一条候选路径，不必构造祖先和候选列表。
    if (std::all_of(parts.begin() + 1, parts.end(), [](const auto& part) { return part.directChild; }))
    {
        auto parent = leaf.parent;
        for (size_t i = parts.size() - 1; i > 0; --i)
        {
            const auto node = mirror.Find(parent);
            if (!node || !MatchPart(parts[i - 1], *node))
            {
                return false;
            }
            parent = node->parent;
        }
        return true;
    }
    const auto ancestors = mirror.Ancestors(leaf.handle);
    std::vector<size_t> candidates{0};
    for (size_t i = parts.size() - 1; i > 0; --i)
    {
        std::vector<size_t> next;
        const auto test = [&](size_t depth) {
            const auto node = mirror.Find(ancestors[depth]);
            if (node && MatchPart(parts[i - 1], *node))
            {
                next.push_back(depth + 1);
            }
        };
        if (parts[i].directChild)
        {
            for (auto depth : candidates)
            {
                if (depth < ancestors.size())
                {
                    test(depth);
                }
            }
        }
        else
        {
            for (auto depth = candidates.front(); depth < ancestors.size(); ++depth)
            {
                test(depth);
            }
        }
        if (next.empty())
        {
            return false;
        }
        candidates = std::move(next);
    }
    return true;
}
} // namespace gp::engine::xaml
