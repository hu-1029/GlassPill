#pragma once
#include <gp/ui/framework/element.h>

#include <wil/com.h>

#include <dwrite.h>

namespace gp::ui::framework
{
wil::com_ptr<IDWriteTextLayout> LayoutText(std::wstring_view text, Size available, TextStyle style);
Size MeasureText(std::wstring_view text, Size available, TextStyle style);
} // namespace gp::ui::framework
