#requires -Version 5.1
# 仅用合成计数验证解析，不访问桌面、注册表或用户日志。
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '..\testlab\boot-timeline.ps1')
$hz = [Diagnostics.Stopwatch]::Frequency
$start = $hz * 3
$lines = foreach ($event in 'DllMain','SsoOpen','Initialize','XamlHostHook','HookAttach','BackgroundWrite','TrayVisible') {
    if ($event -eq 'DllMain') { $tick = $start }
    "[boot] pid=51 run=$start event=$event qpc=$tick hz=$hz"
    $tick += $hz
}
$noise = @("[boot] pid=52 run=$start event=Injected qpc=$start hz=$hz",
           "[boot] pid=51 run=1 event=Injected qpc=2 hz=$hz")
$params = @{ ExplorerPid=51; Since=($start - 1); Until=($hz * 12); Mode='XamlHostHook' }
[array]::Reverse($lines)
$row = ConvertFrom-BootTimeline @params -Lines ($lines + $noise)
if ($row.Status -ne 'Observed' -or $row.LeadUs -ne 1e6 -or $row.AttachUs -ne 4e6) { throw '乱序或进程隔离失败' }
$row = ConvertFrom-BootTimeline @params -Lines $lines -ExternalVisible ($start - $hz)
if ($row.LeadUs -ne -6e6) { throw '早于 DLL 的外部观测丢失' }
$row = ConvertFrom-BootTimeline @params -Lines ($lines -replace 'HookAttach','Attach')
if ($row.Status -ne 'Fallback') { throw '未发现回退' }
$row = ConvertFrom-BootTimeline @params -Lines ($lines -replace 'TrayVisible','TrayAlreadyVisible')
if ($row.Status -ne 'AlreadyVisible') { throw '首次快照不可当作显示事件' }
$row = ConvertFrom-BootTimeline @params -Lines ($lines -notmatch 'BackgroundWrite')
if ($row.Status -ne 'Incomplete' -or $null -ne $row.LeadUs) { throw '缺失写入被误计为成功' }
$row = ConvertFrom-BootTimeline @params -Lines ($lines -replace 'XamlHostHook','Injected')
if ($row.Status -ne 'WrongSource') { throw '未排除注入路径' }
$row = ConvertFrom-BootTimeline @params -Lines $noise
if ($row.Status -ne 'Incomplete' -or $row.RunQpc) { throw '复用了历史进程' }
