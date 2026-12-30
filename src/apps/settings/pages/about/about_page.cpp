#include "about_page.h"

#include <gp/base/core/strings.h>
#include <gp/base/i18n/i18n.h>
#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/controls/settings_card.h>
#include <gp/ui/framework/controls/settings_expander.h>
#include <gp/ui/framework/controls/text_block.h>
#include <gp/ui/framework/i18n.h>
#include <gp/ui/framework/metrics.h>
#include <gp/version.h>

#include "update_panel.h"

#include <wil/result.h>

#include <string>
#include <string_view>

namespace gp::apps::settings
{

namespace
{

using ui::framework::Element;
using ui::framework::HyperlinkButton;
using ui::framework::InfoBar;
using ui::framework::Orientation;
using ui::framework::SettingsCard;
using ui::framework::Severity;
using ui::framework::StackPanel;
using ui::framework::TextBlock;
using ui::framework::TextLevel;
using ui::framework::Tr;
using namespace ui::framework::metrics;

void AddLicense(Element& root, std::wstring title, std::wstring file, std::wstring_view resource)
{
    // 与 MSI 同源的只读资源；展开后由页面滚动，正文换行且不省略。
    const auto bytes = base::i18n::LoadEmbeddedResource(nullptr, resource);
    THROW_IF_FAILED(bytes.Error());
    auto& card = AddChildElement<ui::framework::SettingsExpander>(root, L"\uE8A5", std::move(title), std::move(file));
    AddChildElement<TextBlock>(card, base::core::Utf8ToWide(bytes.Value()), TextLevel::Body, true, false);
}

} // namespace

AboutPage::AboutPage(AppContext& context) noexcept : m_context(context) {}

std::wstring AboutPage::Title() const
{
    return Tr("settings.nav.about");
}

std::wstring AboutPage::Icon() const
{
    return L"\uE946";
}

void AboutPage::BuildContent(Element& root)
{
    AddChildElement<TextBlock>(root, Tr("settings.about.title"), TextLevel::Title);
    AddChildElement<TextBlock>(root, base::core::Utf8ToWide(GP_PRODUCT_NAME), TextLevel::Subtitle);
    AddChildElement<TextBlock>(root, Tr("settings.about.product_desc"), TextLevel::Body);
    AddChildElement<TextBlock>(root, base::core::Utf8ToWide(GP_COPYRIGHT), TextLevel::Caption);

    // 版本号与提交号
    std::wstring versionText = GP_VERSION_WSTRING;
    const std::wstring label = base::core::Utf8ToWide(GP_VERSION_LABEL);
    if (!label.empty())
    {
        versionText.append(L" (");
        versionText.append(label);
        versionText.push_back(L')');
    }

    auto& versionCard = AddChildElement<SettingsCard>(root, L"\uE946", Tr("settings.about.version"));
    AddChildElement<TextBlock>(versionCard, std::move(versionText), TextLevel::Body, true, false);

    AddUpdatePanel(root, m_context);

    auto& commitCard = AddChildElement<SettingsCard>(root, L"\uE943", Tr("settings.about.commit"));
    AddChildElement<TextBlock>(commitCard, base::core::Utf8ToWide(GP_GIT_COMMIT), TextLevel::Body, true, false);

    // 官网和反馈链接占位
    AddChildElement<TextBlock>(root, Tr("settings.about.links"), TextLevel::Subtitle);
    auto& linkRow = AddChildElement<StackPanel>(root, Orientation::Adaptive, kGap);
    auto& websiteLink = AddChildElement<HyperlinkButton>(linkRow, Tr("settings.about.website"));
    auto& feedbackLink = AddChildElement<HyperlinkButton>(linkRow, Tr("settings.about.feedback"));

    m_linkNotice = &AddChildElement<InfoBar>(root, Severity::Info, L"");
    m_linkNotice->SetVisible(false);

    websiteLink.onClick = [this] {
        if (m_linkNotice != nullptr)
        {
            m_linkNotice->SetMessage(Severity::Info, Tr("settings.about.link_placeholder_website"));
            m_linkNotice->SetVisible(true);
        }
    };
    feedbackLink.onClick = [this] {
        if (m_linkNotice != nullptr)
        {
            m_linkNotice->SetMessage(Severity::Info, Tr("settings.about.link_placeholder_feedback"));
            m_linkNotice->SetVisible(true);
        }
    };

    AddChildElement<TextBlock>(root, Tr("settings.about.licenses"), TextLevel::Subtitle);
    AddLicense(root, L"GlassPill (GPL-3.0-only)", L"LICENSE", L"GP_LICENSE");
    AddLicense(root, Tr("settings.about.notices"), L"THIRD_PARTY_NOTICES.txt", L"GP_NOTICES");
}

} // namespace gp::apps::settings
