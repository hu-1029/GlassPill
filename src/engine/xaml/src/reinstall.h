#pragma once

#include <gp/base/core/win32.h>

#include <inspectable.h>
#include <memory>
#include <string_view>

struct IXamlDiagnostics;

namespace gp::engine::xaml::detail
{
class TreeSession;

// 已卸载的旧版会固定在当前桌面。名称只用来识别历史会话，不用于加载 DLL。
[[nodiscard]] bool IsLoaderImage(std::wstring_view name) noexcept;
[[nodiscard]] bool NeedsLocalReplay() noexcept;
void RememberIsland(::IInspectable* target) noexcept;
HRESULT ReplayCurrentRoots(const std::shared_ptr<TreeSession>& session, IXamlDiagnostics* diagnostics) noexcept;
} // namespace gp::engine::xaml::detail
