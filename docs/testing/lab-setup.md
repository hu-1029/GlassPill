# Win11 实机校准便携包使用指南

## 准备虚拟机

每个版本先准备一台 x64 虚拟机，有条件再用原生 ARM64 设备或虚拟机补测。请用带交互桌面的干净系统，在虚拟机内操作。注册会影响整台测试机，重启 Explorer 会关闭文件夹窗口，操作前请保存工作并结束文件传输。

| Windows 11 | Build | 建议架构 |
| --- | --- | --- |
| 22H2 | 22621 | x64，可补 ARM64 |
| 23H2 | 22631 | x64，可补 ARM64 |
| 24H2 | 26100 | x64，可补 ARM64 |
| 25H2 | 26200 | x64，可补 ARM64 |

1. 用同一个可通过 UAC 提权的测试账号登录。关闭 TranslucentTB、StartAllBack、ExplorerPatcher、Windhawk 等工具。记录补丁号 UBR、主副屏布局、缩放和深浅色。
2. 在 GitHub Actions 的 **Build → 对应提交 → Artifacts** 下载匹配系统的 `GlassPill-testkit-x64-release.zip` 或 `GlassPill-testkit-arm64-release.zip`。核对仓库和提交，完整解压到本地可写目录，例如 `C:\Lab\Kit`。根目录应有四个脚本、本指南和 `bin`。不要把包解压到部署目标 `C:\GlassPillTest`。
3. 按下节准备恢复入口。安装更新后重新建立干净快照。**每次测试前必须打快照**，命名建议为 `Win11-<build>.<ubr>-<arch>-<提交短号>-pre-<场景>`。基线快照中不得有 GlassPill 注册或诊断 TAP。先拷出结果再还原快照，避免在不同版本之间沿用 DLL 和设置。

## 先准备应急恢复入口

在包根目录的普通 Windows PowerShell 5.1 中运行以下命令，复制独立脚本并创建快捷方式。脚本与快捷方式请保存在仅测试账号可写的本地桌面，防止他人替换。

```powershell
$desktop = [Environment]::GetFolderPath('DesktopDirectory')
$reset = Join-Path $desktop 'emergency-reset.ps1'
Copy-Item -LiteralPath .\emergency-reset.ps1 -Destination $reset -Force
$link = (New-Object -ComObject WScript.Shell).CreateShortcut((Join-Path $desktop 'GlassPill 应急恢复.lnk'))
$link.TargetPath = "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe"
$link.Arguments = '-NoProfile -NoExit -ExecutionPolicy Bypass -File "{0}"' -f $reset
$link.WorkingDirectory = $desktop
$link.Save()
$link.TargetPath + ' ' + $link.Arguments
```

右键快捷方式 → 属性 → 快捷方式 → 高级 → 勾选「用管理员身份运行」→ 确定并应用。把上面最后一行输出的完整命令存到虚拟机外，核对实际桌面路径。测试前可预留一个同账号的管理员 PowerShell 窗口。

如果桌面反复重启，按 **Ctrl+Shift+Esc** 打开任务管理器 → 运行新任务，勾选「以系统管理权限创建此任务」，粘贴刚才保存的命令。也可以在已打开的管理员 PowerShell 中直接运行：

```powershell
& (Join-Path ([Environment]::GetFolderPath('DesktopDirectory')) 'emergency-reset.ps1')
```

脚本先写入 `HKCU\Software\GlassPill\General\ForceSafeMode`（DWORD 1），直接删除 HKLM 64 位视图下 GlassLoader 的 ShellServiceObjects 与 CLSID 子键，停止本会话宿主并重启 Explorer。即使产品已损坏，也会尝试把已有的 `crashes` 和 `logs` 复制到 `%LOCALAPPDATA%\GlassPill\recovery-<时间>`。检查报错和任务栏是否稳定。恢复后保留安全模式，先备份诊断文件，再还原干净快照。不要直接重新注入。

## 采集原生基线并回传

在**部署前**，从普通用户终端进入解压目录，使用与系统架构相同的 Windows PowerShell。不要以管理员身份启动采集，XAML 诊断工具需要与 Explorer 权限一致。

```powershell
Set-Location C:\Lab\Kit
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\collect-baseline.ps1
```

- 默认写到包根目录，可用 `-OutputDirectory C:\Lab\Run2` 分开保存多轮采集。同名 ZIP 不会被覆盖。
- `baseline-<build>.<ubr>-<arch>.zip` 内含 `system.json`（系统 DPI、显示器数量、系统主题等）、四份 `sym_probe info` 结果和 `xaml.json`。若 `failed` 非空，保留部分结果与控制台错误，核对缺失模块或任务栏状态后补采。检查 XAML 根节点非空。
- 先在机内检查文件，移除用户名、机器名、个人路径和私密窗口内容。通过虚拟机共享目录将 ZIP 复制到开发机的 `D:\Desktop\GlassPill-baselines\`，附上提交号、显示器布局、各屏缩放和异常说明。不同轮次分目录保存。不要把原始包或崩溃转储提交到公开仓库。
- `xaml_dump_tap.dll` 会留在当前 Explorer 中。拷出结果后还原快照或重启 Explorer，再进行部署测试。

## 部署与重启计时

回到解压目录，从普通用户 PowerShell 选择一种部署方式，接受注册时的 UAC 提示。

```powershell
# 复制到 C:\GlassPillTest 并注册，单独验证下次 Explorer 启动时是否加载
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\deploy-test.ps1

# 或在注册成功后，由原普通用户启动常驻宿主
.\deploy-test.ps1 -StartHost

# 或在注册后立即对当前 Explorer 调用 /inject
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\deploy-test.ps1 -InjectNow
```

部署会停止本会话的旧宿主和设置中心。若旧 DLL 被占用，先还原快照或执行应急恢复并还原干净环境。按需从 `C:\GlassPillTest` 手动启动 `GlassPill.exe` 和 `GlassPillSettings.exe`。

更新原本在运行的宿主时，建议在当前会话恢复运行，确认成功后再注销。完整部署可选 `-StartHost`，与 `-InjectNow` 互斥。如果已在隔离来宾单独更新了 EXE，可直接从普通用户 PowerShell 运行 `.\start-test-host.ps1 -InstallDir 'C:\GlassPillTest'`，目录应指向实际安装位置。两种方式都不会创建登录任务。重登测试前另行核对当前用户已启用自启且任务路径一致。

新版本的首次启动可能耗时数十秒。脚本等进程创建后再观察 4 秒，若提前退出则报错。输出的 `LaunchToCreateMs` 是发起启动到进程创建的时间，未包含这 4 秒。请另行确认透明效果。用 `HostEntry` 的 `autostart=false` 区分升级后本次启动和后续登录启动。测试首次执行的延迟时，应单列未运行过的新版本。详见[升级重登对照](../research/early-load-timing.md#upgrade-login)。

`RequestedUtc` 与 `CreatedUtc` 可用来和同一来宾的性能报告按 UTC 对齐。`LaunchCallMs` 用单调计时器测量整个启动调用，包含 PowerShell 调用开销。两个系统时间相减对极短间隔不够精确，勿将毫秒级差异当成回归。对照扫描报告时，只统计目标文件在创建前时间窗内的区间并集。参见[首次启动与扫描记录](../research/early-load-timing.md#defender-performance)。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\restart-explorer.ps1
```

脚本先取得旧 Explorer 的进程句柄，再请求正常退出。旧进程退出后，只有桌面和任务栏窗口连续缺失 750 ms，且复查仍未出现时，脚本才尝试启动一次 Explorer。若旧进程滞留，脚本会报错并中止后续测试，不强杀进程。若桌面缺失，按 Ctrl+Shift+Esc 使用上面预留的应急入口。

默认等 30 秒，约每 25 ms 检查一次。若旧进程临近超时才退出，至少留 3 秒供新窗口出现。新任务栏须与桌面窗口同属新 Explorer、可见、与屏幕相交且未被 DWM 隐藏。脚本连续观察同一窗口 2 秒后才返回。`TaskbarReadyMs` 从进程创建算到这段稳定期的起点，不含额外观察时间。`PreviousExplorerPid` 和 `PreviousExitMs` 记录旧进程及退出耗时，`LaunchRequested` 记录脚本是否发起启动。仍需目视核对图标、XAML 内容和首帧。

**S6 性能采样结束后不要自动重启 Explorer。** 保留报告，核对取回的文件，再按测试机的恢复计划回滚。反注册和重启后的桌面恢复应分开验证，详见[性能报告](performance-report.md)。

## B11-S4 首帧采集

只在有干净快照和应急入口的隔离桌面测试。用上面的普通注册方式部署，不加 `-InjectNow`，关闭宿主及其他美化工具。使用单屏、全宽、桌面全透明，保持终端非最大化。先开始录屏，再从普通用户 PowerShell 运行以下命令。首帧闪烁输入 y，无闪烁输入 n，无法判断按回车。

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\measure-boot-flash.ps1 -SnapshotConfirmed -AskVisual
```

两种模式各重启五次，每轮等崩溃保护计数清零。脚本退出时恢复原 EarlyAttachMode，当前 Explorer 沿用最后一轮模式直至下次启动。请保留逐轮 CSV。若使用录屏复核可省略 `-AskVisual`，按轮次补填 Visual。异常断电时请还原快照。

注销重登另测。在干净快照下分别使用默认值和 `HKCU\Software\GlassPill\General\EarlyAttachMode` DWORD 1，手动注销并重新登录，登录后立即运行以下对应的一条命令。该选项只采集当前 Explorer，不会注销或重启。测试后还原快照。

```powershell
.\measure-boot-flash.ps1 -CurrentLogon ShellServiceObject -AskVisual
.\measure-boot-flash.ps1 -CurrentLogon XamlHostHook -AskVisual
```

回传 CSV、测试包版本、显示配置、视觉复核结论和脱敏后的 `[boot]` 行。文件中的时间差只能用于定位问题，不能单独证明首帧透明。

## 补采 Shell 窗口状态

在普通用户 PowerShell 运行 collect-window-baseline.ps1 -OutputDirectory <本轮目录>。脚本依次触发 Ctrl+Esc、Win+S、Win+Tab 并用 Escape 收起；运行期间不要操作键鼠。输出 windows.json 只记录窗口身份与状态，不记录标题。场景名代表请求按键，必须核对实际界面和前台身份。关闭后窗口已销毁时不伪造 cloak=0；原始 HWND 须脱敏后提交。
