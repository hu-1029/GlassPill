#requires -Version 5.1
# 在独立测试进程模拟 Shell 窗口和进程生命周期，不接触真实任务栏。
$ErrorActionPreference = 'Stop'
if ('GlassPillLab.Tray' -as [type]) { throw '需要独立的 PowerShell 测试进程' }
Add-Type -Namespace GlassPillLab -Name Tray -MemberDefinition @'
public static int Current;
public static int Next;
public static int Starts;
public static int VisibleChecks;
public static bool Transient;
public static bool StaleDesktop;
public static IntPtr FindWindow(string name, string title) { return new IntPtr(Current); }
public static IntPtr GetShellWindow() { return new IntPtr(StaleDesktop ? 20 : Current); }
public static bool IsTrayVisible(IntPtr hwnd) { return hwnd != IntPtr.Zero && (++VisibleChecks == 1 || !Transient); }
public static uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid) { return pid = (uint)hwnd.ToInt32(); }
public static bool PostMessage(IntPtr hwnd, uint msg, IntPtr w, IntPtr l) { Current = Next; return true; }
'@
function Get-ItemProperty { [pscustomobject]@{CurrentBuildNumber='22621'} }
function Get-Process {
    param([int]$Id)
    [pscustomobject]@{ProcessName='explorer'; Id=$Id; HasExited=$false; StartTime=[DateTime]::Now}
}
function Start-Process {
    [GlassPillLab.Tray]::Starts++
    [GlassPillLab.Tray]::Current = 21
}
foreach ($next in 0, 22) {
    [GlassPillLab.Tray]::Starts = 0
    [GlassPillLab.Tray]::Current = 20
    [GlassPillLab.Tray]::Next = $next
    $row = & "$PSScriptRoot\..\testlab\restart-explorer.ps1" -TimeoutSeconds 5
    if ($next -eq 0 -and ($row.ExplorerPid -ne 21 -or [GlassPillLab.Tray]::Starts -ne 1)) { throw '旧进程滞留时未正确恢复桌面' }
    if ($next -eq 22 -and ($row.ExplorerPid -ne 22 -or [GlassPillLab.Tray]::Starts)) { throw '重复启动了系统已重建的 Shell' }
}
foreach ($case in 'Transient','StaleDesktop') {
    [GlassPillLab.Tray]::Current = 20
    [GlassPillLab.Tray]::VisibleChecks = 0
    [GlassPillLab.Tray]::Transient = $case -eq 'Transient'
    [GlassPillLab.Tray]::StaleDesktop = $case -eq 'StaleDesktop'
    try {
        & "$PSScriptRoot\..\testlab\restart-explorer.ps1" -TimeoutSeconds 1
        throw "误报桌面已恢复 $case"
    } catch {
        if ($_.Exception.Message -notmatch '稳定可见超时') { throw }
    }
    if ([GlassPillLab.Tray]::Starts -or [GlassPillLab.Tray]::VisibleChecks -lt 2) { throw "未持续检查任务栏 $case" }
}
