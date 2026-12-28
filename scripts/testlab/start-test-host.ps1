#requires -Version 5.1
# 宿主更新后在原用户会话中正常启动，单独记录进程创建时间。不会修改登录任务。
[CmdletBinding()]
param([string]$InstallDir = 'C:\GlassPillTest')

$ErrorActionPreference = 'Stop'
$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw '请从普通用户 PowerShell 启动宿主。'
}
$exe = Join-Path $InstallDir 'GlassPill.exe'
if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw "找不到已部署的宿主 $exe" }
$session = (Get-Process -Id $PID).SessionId
if (Get-Process -Name GlassPill -ErrorAction SilentlyContinue | Where-Object SessionId -eq $session) {
    throw '当前会话已有 GlassPill。请核对运行版本，不能将重复启动计为新版首次启动。'
}

# 跨日志关联使用 UTC。另用单调计时器测量调用耗时，避免把来宾时钟校正误判为启动延迟。
$timer = [Diagnostics.Stopwatch]::new()
$begin = [DateTime]::UtcNow
$timer.Start()
$process = Start-Process -FilePath $exe -WorkingDirectory $InstallDir -PassThru -WindowStyle Hidden
$timer.Stop()
# 留出时间检查单实例转发、版本不支持或启动失败导致的退出。存活不代表任务栏已完成写入。
if ($process.WaitForExit(4000)) {
    throw "GlassPill 已提前退出，退出码 $($process.ExitCode)。请检查宿主日志。"
}
$created = $process.StartTime.ToUniversalTime()
[pscustomobject]@{
    HostPid = $process.Id
    RequestedUtc = $begin.ToString('o')
    CreatedUtc = $created.ToString('o')
    LaunchToCreateMs = [math]::Round(($created - $begin).TotalMilliseconds, 3)
    LaunchCallMs = [math]::Round($timer.Elapsed.TotalMilliseconds, 3)
}
