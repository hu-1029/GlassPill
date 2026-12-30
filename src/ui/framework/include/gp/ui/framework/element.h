#pragma once
#include <gp/base/core/win32.h>
#include <gp/ui/framework/theme.h>

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct IRawElementProviderSimple;

namespace gp::ui::framework
{
struct ControlText;

// 布局、绘制和输入共用客户区 DIP 坐标，边界右侧和下侧不包含在内。
struct Point
{
    float x{}, y{};
};

struct Size
{
    float width{}, height{};
    bool operator==(const Size&) const = default;
};

struct Rect
{
    float x{}, y{}, width{}, height{};
    bool operator==(const Rect&) const = default;
    [[nodiscard]] bool Contains(Point point) const noexcept;
};

struct TextStyle
{
    float size;
    bool center{};
    bool wrap{};
    bool ellipsis{true};
    bool semibold{};
    bool icon{};
};

class Canvas
{
  public:
    virtual ~Canvas() = default;
    virtual void PushClip(Rect rect) noexcept = 0;
    virtual void PopClip() noexcept = 0;
    virtual void Fill(Rect rect, Color color) noexcept = 0;
    virtual void Text(std::wstring_view text, Rect rect, float fontSize, Color color) = 0;
    virtual void Label(std::wstring_view text, Rect rect, TextStyle style, Color color) = 0;
    virtual void Rounded(Rect rect, float radius, Color fill, Color border = {}, float stroke = 0) noexcept = 0;
};

enum class MouseAction
{
    Move,
    Down,
    Up,
    Wheel
};
struct MouseEvent
{
    MouseAction action;
    Point position;
    float wheelDelta{}; // DIP，正值向下，保留高精度滚轮的小数部分。
};

struct KeyEvent
{
    unsigned key;
    bool down;
};

class Element
{
  public:
    Element() = default;
    virtual ~Element() = default;
    Element(const Element&) = delete;
    Element& operator=(const Element&) = delete;

    Size Measure(Size available);
    void Arrange(Rect bounds);
    void Render(Canvas& canvas, const Theme& theme);
    [[nodiscard]] Element* HitTest(Point point) noexcept;
    [[nodiscard]] Size DesiredSize() const noexcept
    {
        return m_desired;
    }
    [[nodiscard]] Rect Bounds() const noexcept
    {
        return m_bounds;
    }

    HRESULT AddChild(std::unique_ptr<Element> child) noexcept;
    void ClearChildren() noexcept;
    [[nodiscard]] Element* Parent() const noexcept
    {
        return m_parent;
    }
    [[nodiscard]] std::span<const std::unique_ptr<Element>> Children() const noexcept
    {
        return m_children;
    }
    void SetVisible(bool visible) noexcept;
    [[nodiscard]] bool Visible() const noexcept
    {
        return m_visible;
    }
    void SetFocusable(bool focusable) noexcept;
    [[nodiscard]] bool Focusable() const noexcept
    {
        return m_focusable;
    }
    void SetEnabled(bool enabled) noexcept;
    [[nodiscard]] bool Enabled() const noexcept;
    bool Focus(bool keyboard = false) noexcept;
    bool MoveFocus(bool reverse = false) noexcept;
    [[nodiscard]] bool KeyboardFocused() const noexcept
    {
        return m_focused && m_keyboard;
    }
    void ShowKeyboardFocus() noexcept;
    void UpdateHover(Element* hit) noexcept;
    virtual void CancelInput() noexcept {}
    virtual void BringIntoView(Rect) noexcept {}
    // 浮层仍属于逻辑控件树，由根节点在所有普通子项之后绘制和优先命中。
    Element* Overlay() noexcept;
    bool IsOverlay() const noexcept
    {
        return m_overlay;
    }
    virtual void Dismiss() noexcept
    {
        SetVisible(false);
    }
    void ClearFocus() noexcept;
    [[nodiscard]] Element* Focused() noexcept;
    void Invalidate() const noexcept;

    virtual bool OnMouse(const MouseEvent&)
    {
        return false;
    }
    virtual bool OnChar(wchar_t)
    {
        return false;
    }
    void SetAccessibleName(std::wstring_view name)
    {
        m_name = name;
        m_defaultName = nullptr;
    }
    std::wstring_view AccessibleName() const noexcept;
    HRESULT GetAutomationProvider(IRawElementProviderSimple** provider) noexcept;
    virtual bool OnKey(const KeyEvent&)
    {
        return false;
    }
    // 返回 true 时窗口才安排下一帧。
    bool Advance(float seconds);

  protected:
    [[nodiscard]] HWND Window() const noexcept;
    const ControlText* m_defaultName{};
    bool m_overlay{};
    virtual void OnHover(bool) noexcept {}
    virtual void OnChildAdded(Element&) noexcept {}
    virtual Size OnMeasure(Size available);
    virtual void OnArrange(Rect bounds);
    virtual void OnRender(Canvas&, const Theme&) {}
    virtual bool OnAdvance(float)
    {
        return false;
    }
    virtual bool CanAddChild() const noexcept
    {
        return true;
    }

  private:
    friend class AppWindow;
    friend struct AutomationNode;
    friend struct ControlText;
    mutable std::wstring m_name;
    std::shared_ptr<int> m_automationId;
    HWND m_window{};
    Element* m_parent{};
    std::vector<std::unique_ptr<Element>> m_children;
    Size m_desired{};
    Rect m_bounds{};
    bool m_visible{true};
    bool m_focusable{};
    bool m_focused{};
    bool m_enabled{true};
    bool m_keyboard{};
    bool m_hovered{};
};

enum class Orientation
{
    Vertical,
    Horizontal,
    // 操作组优先横排，容不下时按原顺序纵排并重新测量。
    Adaptive
};

class StackPanel final : public Element
{
  public:
    explicit StackPanel(Orientation orientation = Orientation::Vertical, float spacing = 0) noexcept;

  protected:
    Size OnMeasure(Size available) override;
    void OnArrange(Rect bounds) override;

  private:
    Orientation m_orientation;
    bool m_stacked = false;
    float m_spacing;
};

// 等宽等高，按行填充，可见子项自动换行。
class Grid final : public Element
{
  public:
    explicit Grid(size_t columns) noexcept;

  protected:
    Size OnMeasure(Size available) override;
    void OnArrange(Rect bounds) override;

  private:
    size_t m_columns;
    size_t Rows() const noexcept;
};

class ScrollViewer final : public Element
{
  public:
    bool OnMouse(const MouseEvent& event) override;
    void BringIntoView(Rect rect) noexcept override;
    [[nodiscard]] float Offset() const noexcept
    {
        return m_offset;
    }

  protected:
    bool CanAddChild() const noexcept override
    {
        return Children().empty();
    }
    Size OnMeasure(Size available) override;
    void OnArrange(Rect bounds) override;
    bool OnAdvance(float seconds) override;

  private:
    float m_extent{};
    float m_target{};
    float m_offset{};
};
} // namespace gp::ui::framework
