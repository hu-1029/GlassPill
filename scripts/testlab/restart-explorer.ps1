#requires -Version 5.1
[CmdletBinding()]
param([ValidateRange(1, 300)][int]$TimeoutSeconds = 30)

$ErrorActionPreference = 'Stop'
if ([int](Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion').CurrentBuildNumber -lt 22621) {
    throw '仅支持 Windows 11 Build 22621 及以上。'
}
if (-not ('GlassPillLab.Tray' -as [type])) {
    Add-Type -Namespace GlassPillLab -Name Tray -MemberDefinition @'
[DllImport("user32.dll", CharSet=CharSet.Unicode)]
public static extern IntPtr FindWindow(string className, string title);
[DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hwnd);
[DllImport("user32.dll")] static extern IntPtr MonitorFromWindow(IntPtr hwnd, uint flags);
[DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr hwnd, uint attribute, out uint value, uint size);
public static bool IsTrayVisible(IntPtr hwnd) {
    uint cloaked;
    return hwnd != IntPtr.Zero && IsWindowVisible(hwnd) && MonitorFromWindow(hwnd, 0) != IntPtr.Zero
        && DwmGetWindowAttribute(hwnd, 14, out cloaked, 4) == 0 && cloaked == 0; // DWMWA_CLOAKED
}
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
[DllImport("user32.dll")] public static extern IntPtr GetShellWindow();
[DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd, uint msg, IntPtr w, IntPtr l);
'@
}

function Get-TaskbarOwner {
    param([IntPtr]$Window)
    [uint32]$owner = 0
    [void][GlassPillLab.Tray]::GetWindowThreadProcessId($Window, [ref]$owner)
    if ($owner) { Get-Process -Id $owner -ErrorAction SilentlyContinue | Where-Object ProcessName -eq 'explorer' }
}

$tray = [GlassPillLab.Tray]::FindWindow('Shell_TrayWnd', $null)
$old = Get-TaskbarOwner $tray
if (-not $old) { throw '未找到当前桌面的任务栏，无法测量重启。' }

# 先打开旧进程句柄，后续始终等待同一个进程实例。无法监测退出时不动桌面。
if (!$old.Handle -or $old.HasExited -or [GlassPillLab.Tray]::FindWindow('Shell_TrayWnd', $null) -ne $tray) {
    throw '当前 Explorer 已更换或无法监测退出状态。'
}
# 退出可能在 PostMessage 返回前开始，计时必须覆盖完整的请求到退出区间。
$timer = [Diagnostics.Stopwatch]::StartNew()
if (-not [GlassPillLab.Tray]::PostMessage($tray, 0x5B4, [IntPtr]::Zero, [IntPtr]::Zero)) {
    throw '向当前任务栏发送退出请求失败。'
}
$vacant = $null
$launched = $false
$candidate = $null
$exitMs = $null
$deadlineMs = $TimeoutSeconds * 1000
# 首次可见后额外观察两秒。超时后不接受新候选，防止窗口反复重建时无限延期。
while ($timer.ElapsedMilliseconds -lt $deadlineMs -or $candidate) {
    if ($null -eq $exitMs) {
        if (!$old.HasExited) {
            Start-Sleep -Milliseconds 25
            continue
        }
        $exitMs = $timer.ElapsedMilliseconds
        # 即使旧进程临近超时才退出，也要留足系统接管和重建窗口的时间。
        $deadlineMs = [math]::Max([long]$deadlineMs, [long]($exitMs + 3000))
    }
    $tray = [GlassPillLab.Tray]::FindWindow('Shell_TrayWnd', $null)
    if (!$launched -and $tray -eq [IntPtr]::Zero -and [GlassPillLab.Tray]::GetShellWindow() -eq [IntPtr]::Zero) {
        if ($null -eq $vacant) { $vacant = [Diagnostics.Stopwatch]::StartNew() }
        # 退出后再留给系统自行拉起的机会。临近启动时重新核对两个窗口，避免重复启动。
        if ($vacant.ElapsedMilliseconds -ge 750 -and
            [GlassPillLab.Tray]::FindWindow('Shell_TrayWnd', $null) -eq [IntPtr]::Zero -and
            [GlassPillLab.Tray]::GetShellWindow() -eq [IntPtr]::Zero) {
            Start-Process "$env:SystemRoot\explorer.exe" -WorkingDirectory $env:SystemRoot
            $launched = $true
        }
    } else { $vacant = $null }
    $ready = $false
    if ([GlassPillLab.Tray]::IsTrayVisible($tray)) {
        $current = Get-TaskbarOwner $tray
        [uint32]$desktopOwner = 0
        [void][GlassPillLab.Tray]::GetWindowThreadProcessId([GlassPillLab.Tray]::GetShellWindow(), [ref]$desktopOwner)
        $ready = $current -and $current.Id -ne $old.Id -and $current.Id -eq $desktopOwner
    }
    if (!$ready) {
        $candidate = $null
    } elseif (!$candidate -or $candidate.Tray -ne $tray -or $candidate.ExplorerPid -ne $current.Id) {
        if ($timer.ElapsedMilliseconds -ge $deadlineMs) { break }
        $candidate = [pscustomobject]@{
            Tray = $tray
            ExplorerPid = $current.Id
            TaskbarReadyMs = [math]::Round(([DateTime]::Now - $current.StartTime).TotalMilliseconds)
            Since = $timer.ElapsedMilliseconds
        }
    } elseif ($timer.ElapsedMilliseconds - $candidate.Since -ge 2000) {
        [pscustomobject]@{
            ExplorerPid = $candidate.ExplorerPid
            TaskbarReadyMs = $candidate.TaskbarReadyMs
            PreviousExplorerPid = $old.Id
            PreviousExitMs = $exitMs
            LaunchRequested = $launched
        }
        return
    }
    Start-Sleep -Milliseconds 25
}
if (!$old.HasExited) {
    throw "旧 Explorer 未退出（PID=$($old.Id)），停止重启测试。若桌面缺失，请按 Ctrl+Shift+Esc 使用已预留的应急恢复入口。"
}
throw "等待新 Shell_TrayWnd 稳定可见超时（旧 PID=$($old.Id)，退出耗时=$exitMs ms，已发起启动=$launched）。请按 Ctrl+Shift+Esc 检查桌面并使用预留的应急恢复入口。"
