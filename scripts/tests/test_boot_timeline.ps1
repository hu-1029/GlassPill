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
$stages = foreach ($stage in 'SsoFactory','SsoCreate','SsoExec','SiteBound','AdviseBegin','FirstAdd','BackgroundMatch') {
    "[boot] pid=51 run=$start event=$stage qpc=$($start + 4 * $hz) hz=$hz"
}
$row = ConvertFrom-BootTimeline @params -Lines (($lines -notmatch 'SsoOpen') + $stages)
if ($row.Status -ne 'Incomplete' -or $row.Missing -ne 'SsoOpen' -or $row.SsoExecUs -ne 4e6 -or
    $row.FirstAddUs -ne 4e6 -or $row.BackgroundMatchUs -ne 4e6 -or $null -ne $row.AdviseEndUs) {
    throw '分段计数不能补齐缺失的 OPEN，也不能把缺失阶段记为零'
}
if ($null -ne $row.WindowScanBeginUs) { throw '旧日志缺少窗口枚举时刻，不应填零' }
$startup = foreach ($stage in 'TransparencyStart','TransparencySettingsReady','BackgroundStart','WindowScanBegin','WindowScanEnd') {
    "[boot] pid=51 run=$start event=$stage qpc=$($start + 2 * $hz) hz=$hz"
}
$row = ConvertFrom-BootTimeline @params -Lines ($lines + $startup)
if ($row.TransparencyStartUs -ne 2e6 -or $row.TransparencySettingsReadyUs -ne 2e6 -or
    $row.BackgroundStartUs -ne 2e6 -or $row.WindowScanBeginUs -ne 2e6 -or $row.WindowScanEndUs -ne 2e6) {
    throw '背景启动、配置或窗口枚举分段缺失'
}
$row = ConvertFrom-BootTimeline @params -Lines $noise
if ($row.Status -ne 'Incomplete' -or $row.RunQpc) { throw '复用了历史进程' }
if (!(Test-BootSamplePending $row 14.1) -or (Test-BootSamplePending $row 30)) { throw '延迟进入的采集窗口错误' }
$fallback = ($lines -notmatch 'SsoOpen') -replace 'XamlHostHook','Injected' -replace 'HookAttach','Attach'
$row = ConvertFrom-BootTimeline @params -Lines ($fallback -notmatch 'BackgroundWrite')
if (!(Test-BootSamplePending $row 15)) { throw '尚未写入就结束了采集' }
$row = ConvertFrom-BootTimeline @params -Lines $fallback
if ((Test-BootSamplePending $row 15) -or $row.Status -ne 'Incomplete') { throw '兜底写入不能补齐 SSO 事件' }
$row = ConvertFrom-BootTimeline @params -Lines $lines
if (Test-BootSamplePending $row 1) { throw '完整记录未提前结束' }
