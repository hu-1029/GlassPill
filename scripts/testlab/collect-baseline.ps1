#requires -Version 5.1
[CmdletBinding()]
param([string]$OutputDirectory = $PSScriptRoot)

$ErrorActionPreference = 'Stop'
$version = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
$build = [int]$version.CurrentBuildNumber
if ($build -lt 22621) { throw "不支持 Build $build。" }
$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw '请使用与 Explorer 同级的普通用户 PowerShell 采集。'
}
$arch = switch ($env:PROCESSOR_ARCHITECTURE) {
    'AMD64' { 'x64' }
    'ARM64' { 'arm64' }
    default { throw '请使用原生 64 位 PowerShell。' }
}
$bin = Join-Path $PSScriptRoot 'bin'
$probe = Join-Path $bin 'sym_probe.exe'
$dump = Join-Path $bin 'xaml_dump.exe'
foreach ($file in $probe, $dump, (Join-Path $bin 'xaml_dump_tap.dll')) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "缺少 $file。" }
}

if (-not ('GlassPillLab.Display' -as [type])) {
    Add-Type -Namespace GlassPillLab -Name Display -MemberDefinition @'
[DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);
[DllImport("user32.dll")] public static extern uint GetDpiForSystem();
[DllImport("user32.dll")] public static extern int GetSystemMetrics(int index);
'@
}
# PowerShell 控制台可能不感知 DPI，临时切换线程上下文以获取系统 DPI。
$previous = [GlassPillLab.Display]::SetThreadDpiAwarenessContext([IntPtr](-2))
if ($previous -eq [IntPtr]::Zero) { throw '无法设置 DPI 感知上下文。' }
try {
    $dpi = [GlassPillLab.Display]::GetDpiForSystem()
    $monitors = [GlassPillLab.Display]::GetSystemMetrics(80) # SM_CMONITORS
} finally {
    [void][GlassPillLab.Display]::SetThreadDpiAwarenessContext($previous)
}
$personalize = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize'
$light = (Get-ItemProperty $personalize -ErrorAction SilentlyContinue).SystemUsesLightTheme
$theme = if ($null -eq $light) { 'unknown' } elseif ($light) { 'light' } else { 'dark' }

# Taskbar.View.dll 随版本位于不同的 SystemApps 包中，优先取当前桌面实际加载的文件。
$session = (Get-Process -Id $PID).SessionId
$modules = Get-Process -Name explorer -ErrorAction SilentlyContinue |
    Where-Object SessionId -eq $session | ForEach-Object { $_.Modules }
$system = Join-Path $env:SystemRoot 'System32'
$taskbar = ($modules | Where-Object ModuleName -eq 'Taskbar.View.dll' | Select-Object -First 1).FileName
if (-not $taskbar) {
    $taskbar = (Get-ChildItem "$env:SystemRoot\SystemApps\*\Taskbar.View.dll" -File |
        Select-Object -First 1).FullName
}
if (-not $taskbar) { $taskbar = Join-Path $system 'Taskbar.View.dll' }
$targets = @(
    (Join-Path $env:SystemRoot 'explorer.exe')
    $taskbar
    (Join-Path $system 'twinui.pcshell.dll')
    (Join-Path $system 'Windows.UI.Xaml.dll')
)

$directory = New-Item -Path $OutputDirectory -ItemType Directory -Force
$zip = Join-Path $directory.FullName "baseline-$build.$($version.UBR)-$arch.zip"
if (Test-Path -LiteralPath $zip) { throw "$zip 已存在。请先移走或指定其他 -OutputDirectory。" }
$work = Join-Path $directory.FullName ("baseline-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $work | Out-Null
$encoding = [Console]::OutputEncoding
$failed = @()
try {
    [Console]::OutputEncoding = [Text.Encoding]::UTF8
    foreach ($path in $targets) {
        $name = Split-Path -Leaf $path
        $result = & $probe info $path --json
        if ($LASTEXITCODE -ne 0 -or -not $result) {
            $failed += $name
            Write-Warning "[testlab] sym_probe failed for $path (exit $LASTEXITCODE)"
            continue
        }
        $result | Set-Content -LiteralPath (Join-Path $work "$name.json") -Encoding UTF8
    }
    $tree = Join-Path $work 'xaml.json'
    & $dump --out $tree | Out-Host
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $tree) -or (Get-Item -LiteralPath $tree).Length -eq 0) {
        $failed += 'xaml_dump'
    }
    [ordered]@{
        build = $build
        ubr = $version.UBR
        arch = $arch
        dpi = $dpi
        monitorCount = $monitors
        systemTheme = $theme
        failed = $failed
    } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $work 'system.json') -Encoding UTF8

    Compress-Archive -LiteralPath (Get-ChildItem -LiteralPath $work -File).FullName -DestinationPath $zip
    Write-Output $zip
    Remove-Item -LiteralPath $work -Recurse -Force
} finally {
    [Console]::OutputEncoding = $encoding
}
if ($failed.Count) { throw "采集不完整，已保留部分结果。失败项为 $($failed -join ', ')。" }
