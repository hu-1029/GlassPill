#pragma once

// 引擎 <-> 宿主离线符号解析请求与响应协议（遵守依赖铁律 R9：explorer 进程内严禁联网或加载 dbghelp）。
//
// ===========================================================================
// 符号请求与响应交互时序
// ===========================================================================
// 共享文件均位于 %LOCALAPPDATA%\GlassPill\cache\（对应 contracts::ids::kCacheFolder）。
// symbols 目录专用于宿主存放下载的原始 PDB 文件。
// - 偏移缓存文件：contracts::ids::kSymbolCacheFile（symbols-v1.cache），由 kSymbolCacheMutex 保护；
// - 请求队列文件：contracts::ids::kSymbolRequestFile（symbol-requests-v1.txt），由 kSymbolRequestMutex 保护。
//
// 完整单轮交互流程：
// 1. [引擎 / explorer.exe]
//    本地符号偏移缓存未命中且无特征码兜底时，调用 base/pe 的 AppendRequests
//    将（模块完整路径、cacheKey、待解析符号名）追加写入请求文件（自动去重并持有 kSymbolRequestMutex）。
// 2. [引擎 -> 宿主]
//    引擎触发命名事件 Set(contracts::ids::kSymbolRequestEvent)，随后在线程池异步等待
//    contracts::ids::kSymbolResponseEvent（超时上限 kSymbolResponseTimeoutMs），绝不阻塞 UI 线程。
// 3. [宿主 / GlassPill.exe]
//    宿主符号解析服务（services/symbol_resolver）被 kSymbolRequestEvent 唤醒：
//    a) 调用 base/pe 的 ReadRequests 读取待解析批次；
//    b) 按模块分组，读取本地模块重新计算并校验 ModuleIdentity（cacheKey 不一致则跳过，防路径篡改）；
//    c) 通过 WinHTTP 从微软符号服务器下载对应 PDB，并用 dbghelp 解析符号 RVA；
//    d) 将解析结果（包括未找到符号的「不存在」负缓存标记，避免反复请求）原子写回 SymbolCache
//       （持有 kSymbolCacheMutex，写临时文件后 MoveFileExW 原子替换）；
//    e) 调用 ClearRequests 清空已处理的请求队列（持有 kSymbolRequestMutex）。
// 4. [宿主 -> 引擎]
//    宿主触发命名事件 Set(contracts::ids::kSymbolResponseEvent)。
// 5. [引擎 / explorer.exe]
//    引擎收到唤醒后重新 Load 本地偏移缓存（持有 kSymbolCacheMutex）并再次查找目标符号；
//    若等待超时（宿主未运行或离线无网），对应功能优雅降级为不可用并记录日志，不崩溃也不阻塞。

#include <cstdint>

namespace gp::contracts::ipc
{

/// 引擎等待宿主完成符号下载与解析并更新缓存的最大超时时间（单位毫秒：120 秒）。
/// 首次遇到全新 Windows Build 时从微软符号服务器下载 PDB 可能耗时较长，故预留充裕等待窗口。
inline constexpr uint32_t kSymbolResponseTimeoutMs = 120000U;

} // namespace gp::contracts::ipc
