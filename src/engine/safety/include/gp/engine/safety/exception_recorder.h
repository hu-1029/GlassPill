#pragma once

#include <gp/base/core/win32.h>

#include <string_view>

namespace gp::engine::safety
{
/// 在引擎线程上安装一次，重复安装返回 S_FALSE。默认使用产品崩溃目录。
HRESULT InstallExceptionRecorder(HMODULE ourModule) noexcept;
/// 可指定独立诊断目录，便于测试隔离。
HRESULT InstallExceptionRecorder(HMODULE ourModule, std::wstring_view directory) noexcept;
/// 模块卸载前调用，先撤销 VEH，再限时等待后台写入完成。不得在 DllMain 中调用。
void UninstallExceptionRecorder() noexcept;
} // namespace gp::engine::safety
