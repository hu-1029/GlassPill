#pragma once

// 透明任务栏设置页占位实现（B10-S5 骨架阶段使用，B10-S6 替换为完整视图模型与交互控件）。

#include "app_context.h"
#include "page.h"

namespace gp::apps::settings
{

class TaskbarTransparencyPage final : public IPage
{
  public:
    explicit TaskbarTransparencyPage(AppContext& context) noexcept;

    [[nodiscard]] std::wstring Title() const override;
    [[nodiscard]] std::wstring Icon() const override;
    void BuildContent(ui::framework::Element& root) override;

  private:
    AppContext& m_context;
};

} // namespace gp::apps::settings
