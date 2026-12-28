#pragma once

// 关于页：版本号、软件更新、提交哈希、开源组件许可清单及官网/反馈占位链接。

#include <gp/ui/framework/controls/info_bar.h>

#include "app_context.h"
#include "page.h"

namespace gp::apps::settings
{

class AboutPage final : public IPage
{
  public:
    explicit AboutPage(AppContext& context) noexcept;

    [[nodiscard]] std::wstring Title() const override;
    [[nodiscard]] std::wstring Icon() const override;
    void BuildContent(ui::framework::Element& root) override;

  private:
    AppContext& m_context;
    ui::framework::InfoBar* m_linkNotice = nullptr;
};

} // namespace gp::apps::settings
