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

# 旧进程可能仍持有其他对象。判断 Shell 是否已经交接，不能等整个进程退出才恢复桌面。
if (-not [GlassPillLab.Tray]::PostMessage($tray, 0x5B4, [IntPtr]::Zero, [IntPtr]::Zero)) {
    throw '向当前任务栏发送退出请求失败。'
}
$timer = [Diagnostics.Stopwatch]::StartNew()
$vacant = $null
$launched = $false
$candidate = $null
# 首次可见后额外观察两秒。超时后不接受新候选，防止窗口反复重建时无限延期。
while ($timer.Elapsed.TotalSeconds -lt $TimeoutSeconds -or $candidate) {
    $tray = [GlassPillLab.Tray]::FindWindow('Shell_TrayWnd', $null)
    if (!$launched -and $tray -eq [IntPtr]::Zero -and [GlassPillLab.Tray]::GetShellWindow() -eq [IntPtr]::Zero) {
        if ($null -eq $vacant) { $vacant = [Diagnostics.Stopwatch]::StartNew() }
        # 留给系统自行拉起的机会。原进程滞留时也只启动一次，绝不强杀。
        if ($old.HasExited -or $vacant.ElapsedMilliseconds -ge 750) {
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
        if ($timer.Elapsed.TotalSeconds -ge $TimeoutSeconds) { break }
        $candidate = [pscustomobject]@{
            Tray = $tray
            ExplorerPid = $current.Id
            TaskbarReadyMs = [math]::Round(([DateTime]::Now - $current.StartTime).TotalMilliseconds)
            Since = $timer.ElapsedMilliseconds
        }
    } elseif ($timer.ElapsedMilliseconds - $candidate.Since -ge 2000) {
        $candidate | Select-Object ExplorerPid, TaskbarReadyMs
        return
    }
    Start-Sleep -Milliseconds 25
}
if (!$launched -and [GlassPillLab.Tray]::GetShellWindow() -eq [IntPtr]::Zero -and
    [GlassPillLab.Tray]::FindWindow('Shell_TrayWnd', $null) -eq [IntPtr]::Zero) {
    Start-Process "$env:SystemRoot\explorer.exe" -WorkingDirectory $env:SystemRoot
}
throw "等待新 Shell_TrayWnd 稳定可见超时（$TimeoutSeconds 秒，旧 PID=$($old.Id)，已发起启动=$launched）。"
