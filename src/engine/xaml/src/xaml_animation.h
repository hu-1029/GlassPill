#pragma once

#include <gp/base/core/win32.h>
#include <gp/engine/xaml/animation.h>
#include <gp/engine/xaml/rule.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.h>

#include <functional>

namespace gp::engine::xaml::detail
{
// 只能由元素所属 UI 线程调用。unset 和显式 null 必须分开。
void ChangeValue(const winrt::Windows::UI::Xaml::FrameworkElement& element, PropertyId id,
                 const winrt::Windows::UI::Xaml::DependencyProperty& property,
                 const winrt::Windows::Foundation::IInspectable& value, bool unset, TransitionSpec spec,
                 double autoWidth, std::function<void()> completed = {});
void StopTransition(const winrt::Windows::UI::Xaml::FrameworkElement& element, PropertyId id, bool finish);
void CancelElementTransitions(const winrt::Windows::UI::Xaml::FrameworkElement& element);
} // namespace gp::engine::xaml::detail
