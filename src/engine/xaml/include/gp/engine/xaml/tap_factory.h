#pragma once

#include <gp/base/core/win32.h>

#include <guiddef.h>

namespace gp::engine::xaml
{
/// 由加载器的 DllGetClassObject 转发。成功时调用方持有一个 COM 引用。
HRESULT CreateTapClassFactory(REFIID iid, void** result) noexcept;
} // namespace gp::engine::xaml
