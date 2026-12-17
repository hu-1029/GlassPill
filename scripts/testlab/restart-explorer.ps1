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
[DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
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

# 仅请求当前 Shell 正常退出。遇到不响应的版本中止计时，不强杀其他文件夹进程。
if (-not [GlassPillLab.Tray]::PostMessage($tray, 0x5B4, [IntPtr]::Zero, [IntPtr]::Zero) -or
    -not $old.WaitForExit(10000)) {
    throw 'Explorer 未能正常退出，请检查桌面状态。'
}

$timer = [Diagnostics.Stopwatch]::StartNew()
if ([GlassPillLab.Tray]::GetShellWindow() -eq [IntPtr]::Zero) {
    Start-Process "$env:SystemRoot\explorer.exe"
}
while ($timer.Elapsed.TotalSeconds -lt $TimeoutSeconds) {
    $tray = [GlassPillLab.Tray]::FindWindow('Shell_TrayWnd', $null)
    if ([GlassPillLab.Tray]::IsWindowVisible($tray)) {
        $current = Get-TaskbarOwner $tray
        if ($current -and $current.Id -ne $old.Id) {
            # 按任务栏实际所属进程的创建时间计时，兼容系统自动拉起 Shell。
            [pscustomobject]@{
                ExplorerPid = $current.Id
                TaskbarReadyMs = [math]::Round(([DateTime]::Now - $current.StartTime).TotalMilliseconds)
            }
            return
        }
    }
    Start-Sleep -Milliseconds 25
}
throw "等待新 Explorer 的 Shell_TrayWnd 可见超时（$TimeoutSeconds 秒）。"
