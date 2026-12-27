#pragma once

#include <gp/base/core/win32.h>

#include <guiddef.h>
#include <memory>

namespace gp::engine::xaml
{
/// 一次外部诊断调用独享的交接对象。工厂和宿主可以按任意顺序就绪。
class ExternalConnection;
[[nodiscard]] std::shared_ptr<ExternalConnection> MakeExternalConnection();
/// 由加载器的 DllGetClassObject 转发。成功时调用方持有一个 COM 引用。
HRESULT CreateTapClassFactory(REFIID iid, void** result,
                              const std::shared_ptr<ExternalConnection>& connection = {}) noexcept;
} // namespace gp::engine::xaml
