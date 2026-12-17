#pragma once
#include <gp/ui/framework/element.h>

#include <Objbase.h>
#include <UIAutomation.h>

namespace gp::ui::framework
{
LRESULT ReturnAutomationRoot(HWND window, WPARAM wParam, LPARAM lParam, Element& root) noexcept;
void RaiseAutomationFocus(Element& target) noexcept;
} // namespace gp::ui::framework
