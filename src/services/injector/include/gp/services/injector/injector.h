#pragma once

// 宿主侧兜底注入服务：查找当前 Shell explorer 进程、校验加载器版本并通过 InitializeXamlDiagnosticsEx 注入。

#include <gp/base/core/result.h>
#include <gp/base/core/win32.h>
#include <gp/contracts/ipc/shared_state.h>

#include <cstdint>
#include <string>

namespace gp::services::injector
{

/// 兜底注入参数配置。
struct InjectOptions
{
    /// 待注入的 GlassLoader.dll 文件路径。
    std::wstring loaderPath;
    /// 目标 explorer 的 XAML 尚未就绪时的最大额外重试次数（0 表示仅尝试一次不重试）。
    uint32_t retries = 3U;
    /// 每次重试前的等待时长（毫秒）。
    uint32_t retryDelayMs = 1000U;
};

/// 查找当前桌面 Shell 所属 explorer.exe 的进程 ID。
/// 优先通过 GetShellWindow 获取桌面壳窗口归属进程，失败时回退至主任务栏窗口（Shell_TrayWnd）。
/// 失败行为：两个窗口均不存在或无法取得有效 PID 时返回 HRESULT_FROM_WIN32(ERROR_NOT_FOUND)；永不抛异常。
[[nodiscard]] gp::Result<DWORD> FindShellExplorerPid() noexcept;

/// 通过 Windows.UI.Xaml.dll 导出的 InitializeXamlDiagnosticsEx 将 GlassLoader.dll 注入目标 explorer 进程。
/// 注入前校验目标 PID 有效、loaderPath 指向已存在文件且其 VERSIONINFO 版本号与当前宿主完全一致。
/// 当返回 ERROR_NOT_FOUND 等 XAML 未就绪错误时，按 options.retries 与 options.retryDelayMs 自动重试。
/// 失败行为：参数无效返回 E_INVALIDARG；文件缺失返回对应文件错误；版本不一致返回
/// HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)；其余错误返回对应 HRESULT；永不抛异常。
[[nodiscard]] HRESULT InjectLoader(DWORD explorerPid, const InjectOptions& options) noexcept;

/// 根据共享状态快照判断指定 explorer 进程中的引擎是否已加载。
/// 当 explorerPid 非零、engine.enginePid == explorerPid 且状态不为 EngineStatus::NotLoaded 时返回 true；永不抛异常。
[[nodiscard]] bool IsEngineLoaded(const gp::contracts::ipc::SharedStateV1& state, DWORD explorerPid) noexcept;

} // namespace gp::services::injector
