#pragma once

// 设置中心页面抽象接口：每个设置页负责自身标题、图标、控件树构建及显隐生命周期。

#include <gp/ui/framework/element.h>

#include <string>

namespace gp::apps::settings
{

class IPage
{
  public:
    virtual ~IPage() = default;

    /// 导航栏与页面顶部显示标题。
    [[nodiscard]] virtual std::wstring Title() const = 0;

    /// Segoe Fluent Icons 字体图标字形（单字符宽串）。
    [[nodiscard]] virtual std::wstring Icon() const = 0;

    /// 将当前页面的控件树追加到给定的页面根容器（通常为垂直 StackPanel）。
    virtual void BuildContent(ui::framework::Element& root) = 0;

    /// 页面切换到前台可见时调用（可在此刷新动态状态或启动实时订阅）。
    virtual void OnShown() {}

    /// 页面离开前台或主窗口关闭前调用（应停止后台订阅线程等活跃资源）。
    virtual void OnHidden() {}
};

} // namespace gp::apps::settings
