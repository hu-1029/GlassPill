#requires -Version 5.1
[CmdletBinding(DefaultParameterSetName='Restart')]
param(
    [Parameter(ParameterSetName='Restart')][switch]$SnapshotConfirmed,
    [Parameter(Mandatory, ParameterSetName='Logon')]
    [ValidateSet('ShellServiceObject','XamlHostHook')][string]$CurrentLogon,
    [switch]$AskVisual,
    [string]$OutputDirectory = $PWD.Path
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'boot-timeline.ps1')
$os = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
if ([int]$os.CurrentBuildNumber -lt 22621) { throw '需要 Win11 Build 22621 或更高。' }
$arch = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment').PROCESSOR_ARCHITECTURE
$logs = Join-Path $env:LOCALAPPDATA 'GlassPill\logs'
$build = "$($os.CurrentBuildNumber).$($os.UBR)"
$result = Join-Path $OutputDirectory "boot-$build-$arch-$(Get-Date -Format yyyyMMdd-HHmmssfff).csv"
if (!(Test-Path -LiteralPath $OutputDirectory -PathType Container)) { throw '输出目录不存在。' }
if (!$CurrentLogon -and !$SnapshotConfirmed) { throw '仅在已做快照且备有应急恢复入口的测试机上加 -SnapshotConfirmed 运行。' }

# 重启前启动独立观测线程，避免 SSO 在任务栏显示后才进入而产生虚假的提前量。
if (!('GlassPillLab.BootProbe' -as [type])) {
    Add-Type -Namespace GlassPillLab -Name BootProbe -MemberDefinition @'
[DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindow(string name, string title);
[DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
[DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr window);
[DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr window, int id, out int value, int size);
public static uint Owner() {
    uint pid;
    GetWindowThreadProcessId(FindWindow("Shell_TrayWnd", null), out pid);
    return pid;
}
public static System.Threading.Tasks.Task<long[]> Watch(uint oldPid) {
    return System.Threading.Tasks.Task.Run(() => {
        var timer = System.Diagnostics.Stopwatch.StartNew();
        while (timer.ElapsedMilliseconds < 41000) {
            IntPtr window = FindWindow("Shell_TrayWnd", null);
            uint pid;
            int cloaked;
            if (window != IntPtr.Zero && GetWindowThreadProcessId(window, out pid) != 0 &&
                pid != oldPid && IsWindowVisible(window) &&
                DwmGetWindowAttribute(window, 14, out cloaked, 4) == 0 && cloaked == 0)
                return new long[] {pid, System.Diagnostics.Stopwatch.GetTimestamp()};
            System.Threading.Thread.Sleep(1);
        }
        return new long[] {0, 0};
    });
}
'@
}

function Read-BootSample {
    param([int]$Owner, [long]$Since, [long]$External, [string]$Mode, [int]$Iteration)
    $timeout = [Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 350
        $lines = foreach ($name in 'engine.1.log','engine.log') {
            $path = Join-Path $logs $name
            if (Test-Path -LiteralPath $path) {
                Get-Content -LiteralPath $path -Encoding UTF8 -Tail 1500 -ErrorAction SilentlyContinue |
                    Where-Object { $_.Contains("[boot] pid=$Owner ") }
            }
        }
        $row = ConvertFrom-BootTimeline -Lines $lines -ExplorerPid $Owner -Since $Since -Mode $Mode `
            -Until ([Diagnostics.Stopwatch]::GetTimestamp()) -ExternalVisible $External
    } while (($row.Status -eq 'Incomplete' -or $row.Actual -eq 'Unknown') -and $timeout.Elapsed.TotalSeconds -lt 10)
    if ([GlassPillLab.BootProbe]::Owner() -ne $Owner) { throw '采集过程中 Explorer 再次退出，停止测试。' }
    $visual = 'Pending'
    if ($AskVisual) {
        $answer = Read-Host "$Mode #$Iteration 首帧是否闪烁？y = 闪烁，n = 未闪烁，回车 = 待核对录像"
        if ($answer -eq 'y') { $visual = 'Flash' } elseif ($answer -eq 'n') { $visual = 'Clear' }
    }
    $sample = $row | Select-Object @{n='Build';e={$build}}, @{n='Arch';e={$arch}},
        @{n='Scenario';e={if ($CurrentLogon) {'Logon'} else {'Restart'}}},
        @{n='Iteration';e={$Iteration}}, *, @{n='Visual';e={$visual}}
    $sample | Export-Csv -LiteralPath $result -Encoding UTF8 -NoTypeInformation -Append
    $sample | Format-Table Requested,Iteration,ExplorerPid,Status,BackgroundWriteUs,TrayUs,LeadUs,Visual | Out-Host
}

if ($CurrentLogon) {
    $owner = [GlassPillLab.BootProbe]::Owner()
    if (!$owner) { throw '没有找到主任务栏。' }
    $age = ([DateTime]::UtcNow - (Get-Process -Id $owner).StartTime.ToUniversalTime()).TotalSeconds
    $since = [Diagnostics.Stopwatch]::GetTimestamp() - [long](($age + 1) * [Diagnostics.Stopwatch]::Frequency)
    Read-BootSample $owner $since 0 $CurrentLogon 1
} else {
    $principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    if ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { throw '请用普通桌面用户运行。' }
    $general = Get-ItemProperty 'HKCU:\Software\GlassPill\General' -ErrorAction SilentlyContinue
    $feature = Get-ItemProperty 'HKCU:\Software\GlassPill\TaskbarTransparency' -ErrorAction SilentlyContinue
    if ($general.ForceSafeMode -or $general.Enabled -eq 0 -or $feature.Enabled -eq 0 -or
        $feature.Shape -or ($null -ne $feature.'Desktop.Effect' -and $feature.'Desktop.Effect' -ne 1)) {
        throw '请先退出安全模式并启用标准全宽、桌面全透明，避免将未修改背景误判为加载迟到。'
    }
    $sso = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\ShellServiceObjects\{3CE5E967-7A49-4DC4-91A2-28B76087B971}'
    if (!(Test-Path -LiteralPath $sso)) { throw '未找到 SSO 注册，请先用 deploy-test.ps1 部署。' }
    $key = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey('Software\GlassPill\General')
    $name = 'EarlyAttachMode'
    $saved = $key.GetValue($name)
    if ($null -ne $saved -and $key.GetValueKind($name) -ne 'DWord') {
        $key.Dispose()
        throw 'EarlyAttachMode 类型异常，未修改。'
    }
    try {
        foreach ($mode in 'ShellServiceObject','XamlHostHook') {
            $key.SetValue($name, [int]($mode -eq 'XamlHostHook'), 'DWord')
            foreach ($i in 1..5) {
                Write-Host "$mode #$i/5 请观察任务栏首帧或录屏"
                $old = [GlassPillLab.BootProbe]::Owner()
                if (!$old) { throw '没有找到主任务栏。' }
                $since = [Diagnostics.Stopwatch]::GetTimestamp()
                $probe = [GlassPillLab.BootProbe]::Watch($old)
                $restart = & (Join-Path $PSScriptRoot 'restart-explorer.ps1')
                $observed = $probe.GetAwaiter().GetResult()
                if ($observed[0] -ne $restart.ExplorerPid) { throw '外部探针未捕获同一 Explorer 的主任务栏。' }
                Read-BootSample $restart.ExplorerPid $since $observed[1] $mode $i
                # 尊重 CrashGuard 的稳定期，连续重启不清零保护计数。
                $guard = 'HKCU:\Software\GlassPill\Runtime'
                $wait = [Diagnostics.Stopwatch]::StartNew()
                while ((Get-ItemProperty -LiteralPath $guard -ErrorAction SilentlyContinue).ConsecutiveFailures) {
                    if ($wait.Elapsed.TotalSeconds -gt 35) { throw '崩溃保护计数未归零，请检查引擎状态。' }
                    Start-Sleep -Milliseconds 500
                }
            }
        }
    } finally {
        try {
            if ($null -eq $saved) { $key.DeleteValue($name, $false) }
            else { $key.SetValue($name, $saved, 'DWord') }
        } finally { $key.Dispose() }
    }
}
Write-Host "逐轮报告 $result"
Import-Csv -LiteralPath $result | Group-Object Requested | ForEach-Object {
    $valid = @($_.Group | Where-Object Status -eq 'Observed' | ForEach-Object { [double]$_.LeadUs } | Sort-Object)
    $n = $valid.Count
    $minimum = if ($n) { $valid[0] }
    $median = if ($n) { ($valid[[math]::Floor(($n-1)/2)] + $valid[[math]::Floor($n/2)]) / 2 }
    [pscustomobject]@{
        Mode = $_.Name
        Total = $_.Count
        Observed = $n
        MinLeadUs = $minimum
        MedianLeadUs = $median
        HookHits = @($_.Group | Where-Object AttachPath -eq 'HookAttach').Count
        Flash = @($_.Group | Where-Object Visual -eq 'Flash').Count
        Pending = @($_.Group | Where-Object Visual -eq 'Pending').Count
    }
}
