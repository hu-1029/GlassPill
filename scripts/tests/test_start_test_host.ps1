#requires -Version 5.1
# 模拟进程创建和退出，不启动真实宿主或修改登录任务。
$ErrorActionPreference = 'Stop'
$launcher = Join-Path $PSScriptRoot '..\testlab\start-test-host.ps1'
$directory = Join-Path $PSScriptRoot 'mock install'
$fake = @{ Launches = 0; Scenario = $null }
function Get-Process {
    param($Id, $Name)
    if ($Id -eq $PID -or ($Name -eq 'GlassPill' -and $fake.Scenario -eq 'Running')) {
        return [pscustomobject]@{ SessionId = 7 }
    }
    [pscustomobject]@{ SessionId = 8 }
}
function Test-Path {
    param($LiteralPath, $PathType)
    $LiteralPath -eq "$directory\GlassPill.exe" -and $fake.Scenario -ne 'Missing'
}
function Start-Process {
    param($FilePath, $WorkingDirectory, [switch]$PassThru, $WindowStyle)
    if ($FilePath -ne "$directory\GlassPill.exe" -or $WorkingDirectory -ne $directory -or !$PassThru -or $args) {
        throw '启动路径或参数错误'
    }
    $fake.Launches++
    $p = [pscustomobject]@{ Id = 123; StartTime = [datetime]::Now; ExitCode = 0; ExitEarly = ($fake.Scenario -eq 'Exit') }
    $p | Add-Member ScriptMethod WaitForExit { param($ms) if ($ms -ne 4000) { throw '等待时间错误' }; $this.ExitEarly }
    $p
}
function Assert-LaunchFailure($scenarioName, $expected) {
    $fake.Scenario = $scenarioName
    try { & $launcher -InstallDir $directory }
    catch {
        if ($_.Exception.Message -notlike "*$expected*") { throw }
        return
    }
    throw "$scenarioName 未被拒绝"
}
$user = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if ($user.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Assert-LaunchFailure 'Admin' '普通用户'
    if ($fake.Launches) { throw '不应从管理员进程启动' }
    Write-Output '已验证管理员拒绝路径。普通用户分支需在非提权窗口测试。'
    return
}
Assert-LaunchFailure 'Missing' '找不到'
Assert-LaunchFailure 'Running' '已有 GlassPill'
Assert-LaunchFailure 'Exit' '提前退出'
$fake.Scenario = 'OtherSession'
$row = & $launcher -InstallDir $directory
if ($fake.Launches -ne 2 -or $row.HostPid -ne 123 -or $null -eq $row.LaunchToCreateMs) {
    throw '跨会话隔离或创建计时失败'
}
$wallMs = ([DateTimeOffset]::Parse($row.CreatedUtc) - [DateTimeOffset]::Parse($row.RequestedUtc)).TotalMilliseconds
if ($row.RequestedUtc -notlike '*Z' -or $row.CreatedUtc -notlike '*Z' -or
    [math]::Round($wallMs, 3) -ne $row.LaunchToCreateMs -or $null -eq $row.LaunchCallMs -or $row.LaunchCallMs -lt 0) {
    throw '启动调用耗时或 UTC 时间范围不正确'
}
Write-Output '普通用户启动测试通过'
