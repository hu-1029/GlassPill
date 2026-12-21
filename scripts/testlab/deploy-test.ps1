#requires -Version 5.1
[CmdletBinding()]
param([switch]$InjectNow, [switch]$StartHost)

$ErrorActionPreference = 'Stop'
if ($InjectNow -and $StartHost) { throw '请在 -InjectNow 和 -StartHost 中选择一种启动方式。' }
if ($StartHost -and !(Test-Path -LiteralPath "$PSScriptRoot\start-test-host.ps1" -PathType Leaf)) {
    throw '缺少 start-test-host.ps1，请完整解压测试包。'
}
$build = [int](Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion').CurrentBuildNumber
if ($build -lt 22621) { throw "需要 Windows 11 Build 22621 或更高版本，当前为 $build。" }

$bin = Join-Path $PSScriptRoot 'bin'
$target = 'C:\GlassPillTest'
$exe = Join-Path $target 'GlassPill.exe'
$files = 'GlassLoader.dll', 'GlassPill.exe', 'GlassPillSettings.exe', 'sym_probe.exe', 'xaml_dump.exe', 'xaml_dump_tap.dll'
foreach ($file in $files) {
    if (-not (Test-Path -LiteralPath (Join-Path $bin $file) -PathType Leaf)) {
        throw "缺少 bin\$file，请完整解压便携包。"
    }
}

# ARM64 可模拟运行 x64 宿主，却不能让原生 Explorer 加载 x64 DLL。注册前检查 PE 机器类型。
$native = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment').PROCESSOR_ARCHITECTURE
$reader = [IO.BinaryReader]::new([IO.File]::OpenRead((Join-Path $bin 'GlassLoader.dll')))
try {
    $reader.BaseStream.Position = 0x3c
    $reader.BaseStream.Position = $reader.ReadUInt32() + 4
    $machine = $reader.ReadUInt16()
} finally {
    $reader.Dispose()
}
if (-not (($native -eq 'AMD64' -and $machine -eq 0x8664) -or ($native -eq 'ARM64' -and $machine -eq 0xAA64))) {
    throw "GlassLoader.dll 与系统架构 $native 不匹配。"
}

# 只在子进程中提权复制、注册。启动宿主和一次性 /inject 都留在普通用户进程。
$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
$admin = $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $admin) {
    $arguments = '-NoProfile -ExecutionPolicy Bypass -File "{0}"' -f $PSCommandPath
    $child = Start-Process "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" `
        -Verb RunAs -ArgumentList $arguments -PassThru -Wait
    if ($child.ExitCode -ne 0) {
        throw '部署失败。请检查架构和文件占用，旧版仍加载时请先应急恢复或还原快照。'
    }
    if ($InjectNow) {
        $inject = Start-Process $exe -ArgumentList '/inject' -PassThru -Wait
        if ($inject.ExitCode -ne 0) { throw "注册成功，但 /inject 失败，退出码 $($inject.ExitCode)。" }
    }
    if ($StartHost) {
        & "$PSScriptRoot\start-test-host.ps1" -InstallDir $target
    }
    Write-Output "[testlab] Deployed to $target (InjectNow=$InjectNow)"
    return
}
if ($InjectNow -or $StartHost) { throw '请从普通用户 PowerShell 运行启动选项，脚本会单独提权注册。' }

$session = (Get-Process -Id $PID).SessionId
$running = Get-Process -Name GlassPill, GlassPillSettings -ErrorAction SilentlyContinue |
    Where-Object SessionId -eq $session
if ($running.ProcessName -contains 'GlassPill') {
    Start-Process (Join-Path $bin 'GlassPill.exe') -ArgumentList '/quit' -Wait
}
foreach ($process in $running) {
    if ($process.ProcessName -eq 'GlassPillSettings') { [void]$process.CloseMainWindow() }
    if (-not $process.WaitForExit(3000)) {
        $process.Kill()
        if (-not $process.WaitForExit(5000)) { throw "停止 $($process.ProcessName) 超时。" }
    }
}

# 优先复制可能被 Explorer 占用的加载器，避免先更新宿主造成版本不匹配。
New-Item -ItemType Directory -Path $target -Force | Out-Null
foreach ($file in $files) {
    Copy-Item -LiteralPath (Join-Path $bin $file) -Destination $target -Force
}
$register = Start-Process $exe -ArgumentList '/register' -Verb RunAs -PassThru -Wait
if ($register.ExitCode -ne 0) { throw "/register 失败，退出码 $($register.ExitCode)。" }
Write-Output "[testlab] Registered $exe"
