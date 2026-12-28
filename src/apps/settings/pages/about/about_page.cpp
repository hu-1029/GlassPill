#include "about_page.h"

#include <gp/base/core/strings.h>
#include <gp/ui/framework/controls/button.h>
#include <gp/ui/framework/controls/settings_card.h>
#include <gp/ui/framework/controls/text_block.h>
#include <gp/ui/framework/i18n.h>
#include <gp/ui/framework/metrics.h>
#include <gp/version.h>

#include "update_panel.h"

#include <array>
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

struct LicenseEntry
{
    std::wstring_view name;
    std::wstring_view license;
};

constexpr std::array<LicenseEntry, 5U> kOpenSourceComponents = {{
    {L"WIL (Windows Implementation Libraries)", L"MIT License"},
    {L"Microsoft Detours", L"MIT License"},
    {L"C++/WinRT (cppwinrt)", L"MIT License"},
    {L"GoogleTest", L"BSD 3-Clause License"},
    {L"nlohmann/json", L"MIT License"},
}};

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
    AddChildElement<TextBlock>(versionCard, std::move(versionText), TextLevel::Body, false);

    AddUpdatePanel(root, m_context);

    auto& commitCard = AddChildElement<SettingsCard>(root, L"\uE943", Tr("settings.about.commit"));
    AddChildElement<TextBlock>(commitCard, base::core::Utf8ToWide(GP_GIT_COMMIT), TextLevel::Body, false);

    // 官网和反馈链接占位
    AddChildElement<TextBlock>(root, Tr("settings.about.links"), TextLevel::Subtitle);
    auto& linkRow = AddChildElement<StackPanel>(root, Orientation::Horizontal, kGap);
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

    // 开源组件许可清单（正式完整文本将在 B13-S5 补全）
    AddChildElement<TextBlock>(root, Tr("settings.about.licenses"), TextLevel::Subtitle);
    AddChildElement<TextBlock>(root, Tr("settings.about.licenses_note"), TextLevel::Caption);

    for (const auto& entry : kOpenSourceComponents)
    {
        AddChildElement<SettingsCard>(root, L"\uE8A5", std::wstring(entry.name), std::wstring(entry.license));
    }
}

} // namespace gp::apps::settings
