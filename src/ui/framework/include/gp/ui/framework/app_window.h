#pragma once
#include <gp/base/core/result.h>
#include <gp/ui/framework/element.h>

#include <memory>
#include <string_view>

namespace gp::ui::framework
{
// 单主窗口，在同一 UI 线程创建、运行和销毁。size 为窗口外框的 DIP 尺寸。
class AppWindow
{
  public:
    AppWindow() noexcept;
    ~AppWindow();
    HRESULT Create(std::wstring_view title, Size size) noexcept;
    HRESULT SetContent(std::unique_ptr<Element> root) noexcept;
    HRESULT Show(int command = SW_SHOWNORMAL) noexcept;
    gp::Result<int> RunMessageLoop() noexcept;
    [[nodiscard]] HWND Handle() const noexcept;

  private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace gp::ui::framework
