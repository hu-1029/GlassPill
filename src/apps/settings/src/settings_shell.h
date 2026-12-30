#pragma once

// 设置中心主壳控件：左侧 NavigationView + 右侧 ScrollViewer 页面容器，管理页面显隐生命周期与自检布局验证。

#include <gp/ui/framework/controls/navigation_view.h>
#include <gp/ui/framework/element.h>

#include "page.h"

#include <cstddef>
#include <memory>
#include <vector>

namespace gp::apps::settings
{

class SettingsShell final : public ui::framework::Element
{
  public:
    explicit SettingsShell(std::vector<std::unique_ptr<IPage>> pages);
    ~SettingsShell() override;

    /// 切换当前显示页面，自动调用旧页 OnHidden() 与新页 OnShown()。
    void ActivatePage(size_t index);

    /// 返回当前已激活的页面下标。
    [[nodiscard]] size_t ActiveIndex() const noexcept
    {
        return m_activeIndex;
    }

    /// 返回已注册页面数量。
    [[nodiscard]] size_t PageCount() const noexcept
    {
        return m_pages.size();
    }

    /// 依次激活全部页面并执行 Measure / Arrange 布局测量后收起，供 --selftest 与单元测试验证不崩溃。
    void RunSelfTestLayout();

    /// 窗口销毁前显式停用当前活跃页（触发 OnHidden 停止后台线程等资源）。
    void Shutdown() noexcept;

  protected:
    ui::framework::Size OnMeasure(ui::framework::Size available) override;
    void OnArrange(ui::framework::Rect rect) override;
    void OnRender(ui::framework::Canvas& canvas, const ui::framework::Theme& theme) override;

  private:
    std::vector<std::unique_ptr<IPage>> m_pages;
    ui::framework::Element* m_brand = nullptr;
    ui::framework::NavigationView* m_nav = nullptr;
    ui::framework::Element* m_pagesHost = nullptr;
    size_t m_activeIndex = static_cast<size_t>(-1);
};

} // namespace gp::apps::settings
