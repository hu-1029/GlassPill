#pragma once

namespace gp::features::taskbar_transparency::rules
{
// 两个调用方都具有命名导入时才能限定 IAT 拦截范围，否则由函数入口覆盖迟加载的模块。
inline constexpr wchar_t kTaskbarView[] = L"Taskbar.View.dll";
inline constexpr wchar_t kExplorer[] = L"explorer.exe";
inline constexpr char kUser32[] = "user32.dll";
inline constexpr char kCompositionFunction[] = "SetWindowCompositionAttribute";
} // namespace gp::features::taskbar_transparency::rules
