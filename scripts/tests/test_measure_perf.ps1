#requires -Version 5.1
# 只验证采样器布局、日志隔离、计数与 Markdown，不启动产品或访问桌面。
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\..\testlab\measure-perf.ps1"
if ($IdleSeconds -ne 60 -or $Cycles -ne 200) { throw '快速采样默认值已改变。' }
Initialize-PerfProbe
$timing=[GlassPillPerf].GetNestedType('Timing','NonPublic')
if ([Runtime.InteropServices.Marshal]::SizeOf([type]$timing) -ne 292 -or
    [Runtime.InteropServices.Marshal]::OffsetOf($timing,'dropped').ToInt32() -ne 212) {
    throw 'DWM_TIMING_INFO 布局不匹配。'
}
$frequency=[Diagnostics.Stopwatch]::Frequency
$limit=[long][Math]::Ceiling($frequency/500.0)
$events=@(
    "[perf] pid=51 zoomQpc=$frequency changeQpc=$($frequency+$limit)"
    "[perf] pid=51 zoomQpc=$frequency changeQpc=$($frequency+1)"
    "[perf] pid=52 zoomQpc=$frequency changeQpc=$($frequency+1)"
    '[perf] pid=51 zoomQpc=1 changeQpc=2'
    "[perf] pid=51 zoomQpc=$frequency changeQpc=$($frequency-1)"
    "[perf] pid=51 zoomQpc=$frequency changeQpc=$($frequency*3)"
)
$latency=Get-LatencySummary $events 51 $frequency ($frequency*2) 2
if ($latency -notmatch '2/2.*共 1 次' -or
    (Get-LatencySummary $events 9 $frequency ($frequency*2) 2) -notmatch '无法判定') { throw '延迟统计错误。' }
$before=@{1=10;2=5}
$after=@{1=15;2=5}
$switches=Get-SwitchDelta $before $after
if ($switches -ne 5 -or (Get-SwitchDelta @{1=2} @{2=2}) -ne 'N/A' -or
    (Get-SwitchDelta @{} @{}) -ne 'N/A' -or (Get-SwitchDelta @{1=4} @{1=2}) -ne 'N/A') { throw '线程计数错误。' }
$app=[pscustomobject]@{Id=10; ProcessName='GlassPill'}
$shell=[pscustomobject]@{Id=11; ProcessName='explorer'}
$rows=foreach ($p in $app,$shell) {
    foreach ($i in 0,1) {
        [pscustomobject]@{
            Id=$p.Id; Name=$p.ProcessName; Phase="idle-$i"; WorkingSet64=1024
            PrivateMemorySize64=2048; PrivateWS=512+$i; Handles=15; Gdi=17; User=21; Cpu=$i; Time=$i*60000; CpuCycles=12345
        }
    }
}
$drag='N/A'
$build=22621
$ubr=0
$report=Write-PerfTable
if (@($report -match '^\|idle-.*\|12345\|$').Count -ne 4 -or @($report -match '峰值 513 B').Count -ne 2 -or
    !($report -match '切换增量 5，线程数 2 → 2')) {
    throw '采样表缺少进程或混用了工作集与私有字节。'
}
$StartHost='fixture'
$control=$rows[2]
$baseline=$rows[3]
$loaded=$rows[3]
$rows[1].CpuCycles++
$rows[1].Cpu=0
$controlDrag='trayMaxMs=1.234 DWM frames=1, displayed=0, dropped=0 (no display progress)'
$report=Write-PerfTable
if (!($report -match '1 段') -or !($report -match 'idle-0 → idle-1') -or !($report -match '无法判断是否掉帧')) {
    throw '未提示 CPU 时间与周期数的差异或无效呈现计数。'
}
if (@($report -match '^\|idle-.*\|15\|17\|21\|').Count -ne 4 -or !($report -match '未加载时.*trayMaxMs=1.234')) {
    throw 'GUI 资源或未加载移动对照缺失。'
}
Write-Output 'Performance probe tests passed.'
