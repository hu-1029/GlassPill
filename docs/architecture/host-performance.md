# 宿主进程（GlassPill.exe）性能与资源占用审查

> 本文档对应 **B08-S5** 资源占用审查与 **B11-S6** 实机性能验收基线，系统性列出 `GlassPill.exe` 全部线程、内核等待对象、消息唤醒源与内存占用控制手段，证明宿主在空闲状态下**零周期性定时器、零轮询、0.00% CPU 占用**，并给出可复现的实机测量方案。

---

## 一、设计目标与约束

| 指标 | 目标值 | 验收阶段 |
|---|---|---|
| 空闲桌面 CPU 占用率 | 严格 `0.00%`（持续 5 分钟无自发唤醒） | B11-S6 |
| 周期性定时器数量 | `0`（禁止 `SetTimer`、`CreateThreadpoolTimer`、`CreateWaitableTimer`、轮询 `Sleep`） | B08-S5（静态审查） + B11-S6（WPR 验证） |
| 空闲私有工作集（Private Working Set） | `< 10 MB` | B11-S6 |
| 常驻自建线程数 | `2`（主事件循环线程 + 异步日志写盘线程；符号服务复用 OS 线程池等待，不常驻独占线程） | B08-S5 + B11-S6 |

---

## 二、全部线程、等待对象与唤醒来源清单

`GlassPill.exe` 进入稳态运行后，进程内所有可能阻塞等待的执行单元仅包含以下 **3 个**组件，全部基于内核对象或条件变量的无限期阻塞等待（`INFINITE` / 无超时），不存在任何固定周期轮询。

### 2.1 主线程：`HostEventLoop::Run()`

- **实现位置**：`src/apps/host/src/event_loop.cpp`、`src/apps/host/src/supervisor.cpp`、`src/apps/host/src/message_window.cpp`、`src/apps/host/src/tray_icon.cpp`
- **等待原语**：`::MsgWaitForMultipleObjectsEx(count, handles, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE)`
- **稳态超时值**：`INFINITE`（仅在任务栏刚创建或兜底注入重试期间存在**一次性、有上界的绝对期限**，见第 3 节）。

| 类别 | 等待对象 / 消息源 | 标识 / 句柄来源 | 唤醒触发条件 | 稳态空闲期触发频率 |
|---|---|---|---|---|
| 内核对象 | `explorer.exe` 进程句柄 | `OpenProcess(SYNCHRONIZE, FALSE, pid)`（`Supervisor::m_process`） | 仅当受监护的 `explorer.exe` 进程终止时变为 signaled | `0` |
| 内核对象 | 引擎状态通知事件 | `Local\GlassPill.EngineStatus.Event.v1`（自动重置 `NamedEvent`，`HostIpc::m_status`） | 仅当 `GlassLoader.dll` 通过 SeqLock 发布新引擎/功能状态后主动 `SetEvent` | `0` |
| 窗口消息 | `TaskbarCreated` 广播 | 注册消息 `RegisterWindowMessageW(L"TaskbarCreated")`（隐藏顶层广播窗口） | 仅当 `explorer.exe` 启动或崩溃重启并重建任务栏时由系统广播 | `0` |
| 窗口消息 | 跨实例命令消息 | 注册消息 `GlassPill.HostCommand.v1`（`HWND_MESSAGE` 命令窗口） | 仅当用户再次启动 `GlassPill.exe`（如 `/quit`、`/inject`、`/safe`）转发命令时 | `0` |
| 窗口消息 | 主题变更广播 | `WM_SETTINGCHANGE`（过滤 `lParam == 0` 或 `ImmersiveColorSet`） | 仅当用户或系统切换深浅色主题时刷新托盘图标 | `0` |
| 窗口消息 | 托盘用户交互回调 | `WM_APP + 1`（`MessageWindow::kTrayCallbackMessage`） | 仅当用户点击、双击或右键托盘图标时 | `0` |
| 窗口消息 | 会话结束 / 退出 | `WM_ENDSESSION`、`WM_CLOSE`、`WM_QUIT` | 仅当注销、关机或用户主动退出宿主时 | `0` |

### 2.2 符号解析服务：`services::symbol_resolver::RequestProcessor`

- **实现位置**：`src/services/symbol_resolver/src/request_processor.cpp`（宿主入口 `src/apps/host/src/main.cpp` 的 `StartSymbolResolver`）
- **等待原语**：Windows 系统线程池内核等待 `::CreateThreadpoolWait` + `::SetThreadpoolWait(tpWait, requestEvent, nullptr)`（`pftTimeout == nullptr` 表示无限等待，无任何超时回调）
- **线程模型**：复用系统线程池等待基础设施，空闲时不持有专用常驻线程；仅在事件触发时由系统线程池按需调度 `OnWorkCallback`。

| 等待对象 | 标识 | 唤醒触发条件 | 稳态空闲期触发频率 |
|---|---|---|---|
| 符号请求通知事件 | `Local\GlassPill.SymbolRequest.Event.v1`（自动重置 `NamedEvent`） | 仅当 `GlassLoader.dll` 在本地偏移缓存未命中、将新请求写入 `%LOCALAPPDATA%\GlassPill\cache\symbol-requests-v1.txt` 并调用 `SetEvent` 时 | `0` |
| 启动一次性消费 | `::SubmitThreadpoolWork(tpWork)`（仅在 `RequestProcessor::Start` 中调用一次） | 仅在宿主启动瞬间执行一次，检查请求文件是否已有积压未处理项；若为空则立即返回 | 仅启动 1 次，稳态为 `0` |

### 2.3 异步滚动日志写盘线程：`base/log`

- **实现位置**：`src/base/log/src/log.cpp`（`WorkerThreadProc`）
- **等待原语**：`std::condition_variable::wait(lock, predicate)`（无超时版本，绝不使用 `wait_for` / `wait_until`）

| 等待对象 | 唤醒触发条件 | 稳态空闲期触发频率 |
|---|---|---|
| `LoggerState::queueCv` | 仅当进程内其他线程写入新日志、调用 `FlushSync()` 或退出时调用 `ShutdownLogging()` | 空闲时宿主无事件、无日志写入，唤醒频率为 `0` |

### 2.4 冲突检测器：`ConflictDetector`

- **实现位置**：`src/apps/host/src/conflict_detector.cpp`（由 `Supervisor::ScanConflicts` 触发）
- **执行时机**：严格事件驱动，仅在以下两个节点同步执行一次只读快照扫描，扫描完毕立即释放句柄与临时容器：
  1. 宿主启动初始化阶段（`Supervisor::Start()`）；
  2. 监护到新的 `explorer.exe` PID 出现时（`Supervisor::WatchExplorer()`，例如 explorer 崩溃重启后）。
- **零轮询保证**：不创建任何线程、不注册任何定时器，也不主动终止或修改任何外部进程。

---

## 三、零周期性定时器证明

对 `src/apps/host/`、`src/services/symbol_resolver/`、`src/services/injector/`、`src/services/registration/` 与 `src/base/log/` 进行静态代码审查结果如下：

1. **窗口与内核定时器**：全代码库宿主链路中**不存在任何** `SetTimer`、`CreateThreadpoolTimer`、`SetThreadpoolTimer`、`CreateWaitableTimer` / `CreateWaitableTimerEx` 或 `timeSetEvent` 调用。
2. **轮询循环**：宿主主循环与后台工作线程中**不存在任何**定时 `Sleep` 轮询或固定间隔心跳包（`contracts/ipc/protocol.h` 已在协议层禁止心跳轮询，改由 `explorer.exe` 进程句柄等待感知引擎退出）。
3. **唯一有限超时的严格有界性证明**：
   - `HostEventLoop::Run()` 仅在 `m_onTimeout` 非空时向 `MsgWaitForMultipleObjectsEx` 传入有限超时值 `m_deadline - GetTickCount64()`；
   - `m_onTimeout` 仅由 `Supervisor::ArmDeadline()` 根据 `EngineSupervisor::Deadline()` 设置，且触发一次后立即通过 `std::exchange(m_onTimeout, nullptr)` 消费清零；
   - `EngineSupervisor` 的状态转移表保证 `Deadline()` 仅在两个瞬态阶段非空：
     - `AttachPhase::Grace`：收到 `TaskbarCreated` 后一次性等待 `kAttachGraceMs = 3000 ms`，超时或收到引擎 `Running`/`Degraded`/`SafeMode` 状态即离开；
     - `AttachPhase::Retry`：兜底注入失败后一次性等待 `kRetryDelayMs = 1000 ms`，连续失败最多 **3 次**即进入终态 `AttachPhase::Stopped`，永久清空 `Deadline()`；
   - 在成功进入 `AttachPhase::Observing`、达到失败上限 `AttachPhase::Stopped` 或等待重启的 `AttachPhase::WaitingExplorer` / `WaitingTaskbar` 阶段，`EngineSupervisor::Deadline()` 恒为 `std::nullopt`，主循环超时参数恒为 `INFINITE`。
   - 此外，兜底注入调用 `services::injector::InjectLoader` 时显式设置 `options.retries = 0`，禁用服务内部的 `Sleep` 同步重试，避免阻塞消息循环。

因此，在任意稳定桌面会话中，宿主进程在启动后最迟数秒内必然收敛至全 `INFINITE` 阻塞态，此后若无系统事件或用户操作，**CPU 唤醒次数严格为 0**。

---

## 四、内存与空闲工作集控制（目标 `< 10 MB`）

### 4.1 架构级轻量化措施

1. **无重型 UI / 运行时框架**：`GlassPill.exe` 仅使用原生 Win32 消息窗口与 `Shell_NotifyIconW`，不加载 Direct2D、DirectWrite、XAML Islands、WinUI、WebView2 或 .NET/Electron 运行时（设置中心 UI 独立拆分在按需启动的 `GlassPillSettings.exe` 中）。
2. **静态 CRT 与极小依赖面**：全仓库使用 `/MT`，避免拉入冗余 DLL；冲突检测用的 `EnumProcessModulesEx` / `CreateToolhelp32Snapshot` 临时缓冲区在函数返回后立即析构，不常驻缓存。
3. **启动后单次工作集修剪**：在 `src/apps/host/src/main.cpp` 完成日志初始化、消息窗口、托盘图标、符号服务启动、监护初始化与首次冲突扫描后，进入 `eventLoop.Run()` 前调用一次：
   ```cpp
   (void)::SetProcessWorkingSetSize(::GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
   ```
   用于通知 Windows 内存管理器回收一次性启动初始化页（如图标资源加载、初次注册表查询、首次进程与模块快照页）。该调用**仅在启动时执行一次**，不在运行期定时触发，避免反复软缺页抖动。

---

## 五、实机测量方法（供 B11-S6 执行）

在 Windows 11（22H2 / 23H2 / 24H2 / 25H2）实机或虚拟机上运行 Release 构建产物 `GlassPill.exe` 后，按以下步骤完成基线验收。

### 5.1 前置条件

1. 使用 `x64-release`（或 ARM64 设备的 `arm64-release`）产物，确认无调试器附加。
2. 保持桌面空闲（不点击托盘图标、不触发任务栏重建、不打开设置中心），启动 `GlassPill.exe` 后静置 **60 秒**（确保 `kAttachGraceMs` 及任何首次符号解析已完全收敛）。

### 5.2 空闲工作集与 CPU 占用采样（PowerShell）

在管理员或普通 PowerShell 窗口执行以下采样脚本（持续 5 分钟，每 10 秒记录一次）：

```powershell
$proc = Get-Process -Name GlassPill -ErrorAction Stop
$cpuBefore = $proc.TotalProcessorTime
$samples = @()

for ($i = 1; $i -le 30; $i++) {
    $counter = Get-Counter "\Process(GlassPill)\Working Set - Private",
                           "\Process(GlassPill)\Private Bytes",
                           "\Process(GlassPill)\Handle Count",
                           "\Process(GlassPill)\Thread Count"
    $wsMB = [math]::Round(($counter.CounterSamples[0].CookedValue / 1MB), 2)
    $pbMB = [math]::Round(($counter.CounterSamples[1].CookedValue / 1MB), 2)
    $handles = [int]$counter.CounterSamples[2].CookedValue
    $threads = [int]$counter.CounterSamples[3].CookedValue
    $samples += [PSCustomObject]@{
        Sample = $i
        PrivateWorkingSetMB = $wsMB
        PrivateBytesMB = $pbMB
        Handles = $handles
        Threads = $threads
    }
    Start-Sleep -Seconds 10
}

$proc.Refresh()
$cpuDeltaMs = ($proc.TotalProcessorTime - $cpuBefore).TotalMilliseconds
$samples | Format-Table -AutoSize
Write-Output ("5 分钟空闲累计 CPU 耗时: {0:F2} ms（平均占比: {1:F4}%）" -f $cpuDeltaMs, ($cpuDeltaMs / 300000.0 * 100.0))
```

### 5.3 零周期性唤醒验证（Windows Performance Recorder / Process Explorer）

1. **Process Explorer 快速核验**：
   - 打开 Process Explorer → 双击 `GlassPill.exe` → 切换到 **Threads** 页签；
   - 观察 60 秒内所有线程的 **CSwitch Delta（上下文切换增量）**：空闲期间所有线程的 `CSwitch Delta` 应持续保持为 `0`。
2. **WPR / WPA 精确取证（可选深度验收）**：
   - 运行 `wpr -start GeneralProfile -start CPU` 录制 60 秒空闲桌面，执行 `wpr -stop host-idle.etl`；
   - 在 Windows Performance Analyzer（WPA）中过滤进程 `GlassPill.exe`，核查 **CPU Usage (Precise)** 视图中的线程唤醒原因（Readying Thread / Timer Expiration），确认不存在任何 `GlassPill.exe` 自身发起的定时器到期唤醒。

### 5.4 B11-S6 验收判定标准

- **私有工作集（Private Working Set）**：稳态中位数与峰值均 `< 10 MB`；
- **句柄数与私有字节（Private Bytes）**：5 分钟空闲窗口内无单调增长趋势（无内存/句柄泄漏）；
- **空闲 CPU 占用**：5 分钟累计 CPU 时间 `< 15 ms`（平均 CPU 占比 `< 0.01%`，任务管理器显示 `0%`），且 Process Explorer 观察无周期性线程上下文切换。
