#pragma once

#include <string_view>

namespace gp::engine::xaml::rules
{
// B11-S4 按实际导入表和首帧时序校准。只匹配指定模块发起的命名导入。
inline constexpr wchar_t kXamlModule[] = L"windows.ui.xaml.dll";
inline constexpr std::string_view kActivationImports[]{"api-ms-win-core-winrt-l1-1-0.dll", "combase.dll"};
inline constexpr std::string_view kActivationFunction = "RoGetActivationFactory";
inline constexpr std::wstring_view kHostClass = L"Windows.UI.Xaml.Hosting.DesktopWindowXamlSource";
inline constexpr unsigned long kActivationTimeoutMs = 2000;
} // namespace gp::engine::xaml::rules
