#pragma once

// 宿主侧跨进程命令下发辅助：按 contracts/ipc SeqLock 协议向引擎发布 HostCommand 并触发命名事件。

#include <gp/base/core/win32.h>
#include <gp/contracts/ipc/shared_state.h>

#include <string_view>

namespace gp::apps::host
{

/// 向引擎发送一条控制命令（写共享状态 HostSection 并触发 kEngineCommandEvent）。
/// 可传入自定义对象名以支持单元测试隔离；默认使用 contracts/ids 中的正式跨进程名称。
/// 失败行为：共享内存版本不兼容或系统调用失败返回对应 HRESULT；永不抛异常。
[[nodiscard]] HRESULT SendHostCommand(gp::contracts::ipc::HostCommand command,
                                      std::wstring_view sharedStateName = {},
                                      std::wstring_view commandEventName = {}) noexcept;

} // namespace gp::apps::host
