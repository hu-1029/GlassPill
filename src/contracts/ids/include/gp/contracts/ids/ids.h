#pragma once

// GlassPill 跨进程共享的产品标识、COM CLSID 与内核/窗口对象名称契约。
// 依赖铁律 R7：本文件内所有已发布的 GUID、注册表根路径与跨进程对象名称一经发布即冻结，禁止修改。

#include <gp/base/core/win32.h>

#include <cstdint>
#include <guiddef.h>

namespace gp::contracts::ids
{

// ---------------------------------------------------------------------------
// 1. 产品标识与目录名称
// ---------------------------------------------------------------------------

/// 产品名称。
inline constexpr wchar_t kProductName[] = L"GlassPill";

/// 用户级配置与状态的注册表根路径（位于 HKCU 下）。
inline constexpr wchar_t kRegistryRoot[] = L"Software\\GlassPill";

/// 应用数据根目录名（位于 %LOCALAPPDATA% 下）。
inline constexpr wchar_t kAppDataFolder[] = L"GlassPill";

/// 应用数据子目录名（均位于 %LOCALAPPDATA%\GlassPill 下）。
inline constexpr wchar_t kLogsFolder[] = L"logs";
inline constexpr wchar_t kCacheFolder[] = L"cache";
inline constexpr wchar_t kSymbolsFolder[] = L"symbols";
inline constexpr wchar_t kCrashFolder[] = L"crashes";
inline constexpr wchar_t kDumpsFolder[] = L"dumps";

// ---------------------------------------------------------------------------
// 2. 模块与缓存文件名
// ---------------------------------------------------------------------------

/// explorer 进程内早期加载器与引擎主 DLL 文件名。
inline constexpr wchar_t kLoaderDllName[] = L"GlassLoader.dll";

/// 用户进程侧常驻宿主可执行文件名。
inline constexpr wchar_t kHostExeName[] = L"GlassPill.exe";

/// 设置中心可执行文件名。
inline constexpr wchar_t kSettingsExeName[] = L"GlassPillSettings.exe";

/// 本地符号偏移缓存文件名，位于 cache 目录下（即 %LOCALAPPDATA%\GlassPill\cache\）。
/// symbols 目录专用于宿主存放下载的原始 PDB 文件。
inline constexpr wchar_t kSymbolCacheFile[] = L"symbols-v1.cache";

/// 引擎发往宿主的符号请求队列文件名，位于 cache 目录下（即 %LOCALAPPDATA%\GlassPill\cache\）。
/// symbols 目录专用于宿主存放下载的原始 PDB 文件。
inline constexpr wchar_t kSymbolRequestFile[] = L"symbol-requests-v1.txt";

// ---------------------------------------------------------------------------
// 3. COM CLSID（冻结，禁止修改）
// ---------------------------------------------------------------------------

/// 早期加载器的 ShellServiceObject CLSID（冻结，禁止修改）。
/// {3CE5E967-7A49-4DC4-91A2-28B76087B971}
inline constexpr GUID CLSID_GlassLoaderShellService = {
    0x3CE5E967UL,
    0x7A49U,
    0x4DC4U,
    {0x91U, 0xA2U, 0x28U, 0xB7U, 0x60U, 0x87U, 0xB9U, 0x71U},
};

/// XAML 诊断 TAP 对象 CLSID（冻结，禁止修改）。
/// {D8485532-9628-4C99-9CAE-D014DB168D38}
inline constexpr GUID CLSID_GlassXamlTap = {
    0xD8485532UL,
    0x9628U,
    0x4C99U,
    {0x9CU, 0xAEU, 0xD0U, 0x14U, 0xDBU, 0x16U, 0x8DU, 0x38U},
};

// ---------------------------------------------------------------------------
// 4. 跨进程内核对象与命名管道名称（冻结，禁止修改）
// ---------------------------------------------------------------------------

/// 宿主与引擎共享状态内存映射名称（冻结，禁止修改）。
inline constexpr wchar_t kSharedStateName[] = L"Local\\GlassPill.SharedState.v1";
inline constexpr wchar_t kDisplaySnapshotName[] = L"Local\\GlassPill.Displays.v1";

/// 命名事件：宿主 -> 引擎，通知有新命令待处理（冻结，禁止修改）。
inline constexpr wchar_t kEngineCommandEvent[] = L"Local\\GlassPill.EngineCommand.Event.v1";

/// 命名事件：引擎 -> 宿主，通知引擎或功能状态已变化（冻结，禁止修改）。
inline constexpr wchar_t kEngineStatusEvent[] = L"Local\\GlassPill.EngineStatus.Event.v1";

/// 仅测试工具持有，存在时允许引擎记录最大化耗时。无需等待或定时检查。
inline constexpr wchar_t kPerfTraceEvent[] = L"Local\\GlassPill.PerfTrace.Event.v1";

/// 命名事件：引擎 -> 宿主，通知请求文件中有新的符号解析请求（冻结，禁止修改）。
inline constexpr wchar_t kSymbolRequestEvent[] = L"Local\\GlassPill.SymbolRequest.Event.v1";

/// 命名事件：宿主 -> 引擎，通知符号偏移缓存已更新（冻结，禁止修改）。
inline constexpr wchar_t kSymbolResponseEvent[] = L"Local\\GlassPill.SymbolResponse.Event.v1";

/// 命名互斥体：保证用户会话内仅运行一个宿主进程实例（冻结，禁止修改）。
inline constexpr wchar_t kHostSingletonMutex[] = L"Local\\GlassPill.HostSingleton.Mutex.v1";

/// 命名互斥体：保证用户会话内仅运行一个设置中心实例（冻结，禁止修改）。
inline constexpr wchar_t kSettingsSingletonMutex[] = L"Local\\GlassPill.SettingsSingleton.Mutex.v1";

/// 命名互斥体：保护符号偏移缓存文件的跨进程读写同步（冻结，禁止修改）。
inline constexpr wchar_t kSymbolCacheMutex[] = L"Local\\GlassPill.SymbolCache.Mutex.v1";

/// 命名互斥体：保护符号请求队列文件的跨进程读写同步（冻结，禁止修改）。
inline constexpr wchar_t kSymbolRequestMutex[] = L"Local\\GlassPill.SymbolRequest.Mutex.v1";

/// 引擎进程单实例互斥体名称格式串（{} 为 explorer PID，防止同一进程重复加载引擎；冻结，禁止修改）。
inline constexpr wchar_t kEngineInstanceMutexFormat[] = L"Local\\GlassPill.Engine.{}";

/// 设置中心与宿主之间的命名管道路径（冻结，禁止修改）。
inline constexpr wchar_t kSettingsPipeName[] = L"\\\\.\\pipe\\GlassPill.Settings.v1";

// ---------------------------------------------------------------------------
// 5. 窗口类名与注册窗口消息名（冻结，禁止修改）
// ---------------------------------------------------------------------------

/// 宿主隐藏消息窗口类名。
inline constexpr wchar_t kHostWindowClass[] = L"GlassPill.Host.MessageWindow";

/// 设置中心主窗口类名。
inline constexpr wchar_t kSettingsWindowClass[] = L"GlassPill.Settings.MainWindow";

/// Windows 系统广播消息名：任务栏（重新）创建完成通知。
inline constexpr wchar_t kTaskbarCreatedMessage[] = L"TaskbarCreated";

/// 宿主自定义注册消息名：用于单实例命令行转发与控制。
inline constexpr wchar_t kHostCommandMessage[] = L"GlassPill.HostCommand.v1";

// ---------------------------------------------------------------------------
// 6. 最低支持系统版本
// ---------------------------------------------------------------------------

/// 最低支持的 Windows 内部版本号（Windows 11 22H2，Build 22621）。
inline constexpr uint32_t kMinimumBuild = 22621U;

} // namespace gp::contracts::ids
