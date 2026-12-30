#include "text_layout.h"

#include <gp/ui/framework/metrics.h>

#include <wil/result.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>
#include <type_traits>
#include <utility>

namespace gp::ui::framework
{
namespace
{
struct Families
{
    const wchar_t* latin = L"Segoe UI";
    bool yahei = false;
};

Families ResolveFamilies(IDWriteFactory& factory)
{
    wil::com_ptr<IDWriteFontCollection> fonts;
    THROW_IF_FAILED(factory.GetSystemFontCollection(fonts.put()));
    const auto installed = [&](const wchar_t* name) {
        UINT32 index = 0;
        BOOL found = FALSE;
        return SUCCEEDED(fonts->FindFamilyName(name, &index, &found)) && found;
    };
    return {installed(L"Segoe UI Variable") ? L"Segoe UI Variable" : L"Segoe UI", installed(L"Microsoft YaHei UI")};
}

bool Chinese(wchar_t ch) noexcept
{
    return (ch >= 0x3000 && ch <= 0x303F) || (ch >= 0x3400 && ch <= 0x9FFF) || (ch >= 0xFF01 && ch <= 0xFF60);
}
} // namespace

wil::com_ptr<IDWriteTextLayout> LayoutText(std::wstring_view text, Size available, TextStyle style)
{
    // 测量和绘制共享设备无关的格式，弹层也使用同一套字体与截断规则。
    thread_local wil::com_ptr<IDWriteFactory> factory;
    if (!factory)
        THROW_IF_FAILED(::DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                              reinterpret_cast<IUnknown**>(factory.put())));
    thread_local const auto families = ResolveFamilies(*factory.get());
    if (!style.icon)
        style.size *= metrics::TextScaleScope::Factor();
    const auto key = std::make_tuple(style.size, style.center, style.wrap, style.ellipsis, style.semibold, style.icon);
    thread_local std::map<std::remove_const_t<decltype(key)>, wil::com_ptr<IDWriteTextFormat>> formats;
    auto& format = formats[key];
    if (!format)
    {
        wil::com_ptr<IDWriteTextFormat> created;
        THROW_IF_FAILED(factory->CreateTextFormat(
            style.icon ? L"Segoe Fluent Icons" : families.latin, nullptr,
            style.semibold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, style.size, L"en-US", created.put()));
        THROW_IF_FAILED(
            created->SetWordWrapping(style.wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP));
        THROW_IF_FAILED(created->SetParagraphAlignment(
            style.wrap && !style.center ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
        if (style.center)
            THROW_IF_FAILED(created->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
        if (style.ellipsis)
        {
            wil::com_ptr<IDWriteInlineObject> sign;
            THROW_IF_FAILED(factory->CreateEllipsisTrimmingSign(created.get(), sign.put()));
            constexpr DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            THROW_IF_FAILED(created->SetTrimming(&trim, sign.get()));
        }
        format = std::move(created);
    }
    // 堆叠布局的主轴可能无限长，DirectWrite 需要有限布局框。
    const auto limit = [](float value) { return std::clamp(value, 0.0f, 1.0e6f); };
    wil::com_ptr<IDWriteTextLayout> layout;
    THROW_IF_FAILED(factory->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format.get(),
                                              limit(available.width), limit(available.height), layout.put()));
    // 字体按连续文字段选择，混排时不改变拉丁字体和图标字形，缺字交给系统回退。
    if (!style.icon && families.yahei)
    {
        for (size_t i = 0; i < text.size();)
        {
            if (!Chinese(text[i]))
            {
                ++i;
                continue;
            }
            const auto start = i++;
            while (i < text.size() && Chinese(text[i]))
                ++i;
            const DWRITE_TEXT_RANGE range{static_cast<UINT32>(start), static_cast<UINT32>(i - start)};
            THROW_IF_FAILED(layout->SetFontFamilyName(L"Microsoft YaHei UI", range));
            THROW_IF_FAILED(layout->SetLocaleName(L"zh-CN", range));
        }
    }
    return layout;
}

Size MeasureText(std::wstring_view text, Size available, TextStyle style)
{
    DWRITE_TEXT_METRICS measured{};
    THROW_IF_FAILED(LayoutText(text, available, style)->GetMetrics(&measured));
    return {std::min(available.width, std::ceil(measured.widthIncludingTrailingWhitespace)),
            std::min(available.height, std::ceil(measured.height))};
}
} // namespace gp::ui::framework
