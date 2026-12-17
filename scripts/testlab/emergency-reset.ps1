#requires -Version 5.1
#requires -RunAsAdministrator
# 此文件必须能单独复制到桌面。不要依赖便携包、宿主、Explorer 或其他脚本。
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$failures = @()
try {
    $general = [Microsoft.Win32.Registry]::CurrentUser.CreateSubKey('Software\GlassPill\General')
    try {
        $general.SetValue('ForceSafeMode', 1, [Microsoft.Win32.RegistryValueKind]::DWord)
    } finally {
        $general.Dispose()
    }
} catch {
    $failures += "ForceSafeMode - $_"
}

# 对应 contracts/ids 的 CLSID_GlassLoaderShellService 和 services/registration 的两个根。
# 单独尝试每个步骤，键已不存在视为成功，绝不删除公共父键。
$clsid = '{3CE5E967-7A49-4DC4-91A2-28B76087B971}'
$keys = @(
    "SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer\ShellServiceObjects\$clsid"
    "SOFTWARE\Classes\CLSID\$clsid"
)
foreach ($key in $keys) {
    try {
        $machine = [Microsoft.Win32.RegistryKey]::OpenBaseKey('LocalMachine', 'Registry64')
        try {
            $machine.DeleteSubKeyTree($key, $false)
        } finally {
            $machine.Dispose()
        }
    } catch {
        $failures += "$key - $_"
    }
}

# 宿主会在任务栏重建时尝试再次注入。先停止本会话的宿主，再停止本轮 Explorer。
$session = (Get-Process -Id $PID).SessionId
foreach ($name in 'GlassPill', 'explorer') {
    $processes = Get-Process -Name $name -ErrorAction SilentlyContinue | Where-Object SessionId -eq $session
    foreach ($process in $processes) {
        try {
            $process.Kill()
            if (-not $process.WaitForExit(3000)) { throw 'Stop timed out' }
        } catch {
            # 崩溃循环中，枚举到的进程可能已经自行退出。
            if (-not $process.HasExited) { $failures += "$name - $_" }
        }
    }
}
try {
    Start-Sleep -Seconds 2
    if (-not (Get-Process -Name explorer -ErrorAction SilentlyContinue | Where-Object SessionId -eq $session)) {
        Start-Process "$env:SystemRoot\explorer.exe"
    }
} catch {
    $failures += "Explorer - $_"
}

$report = Join-Path $env:LOCALAPPDATA ("GlassPill\recovery-" + (Get-Date -Format 'yyyyMMdd-HHmmss-fff'))
foreach ($folder in 'crashes', 'logs') {
    try {
        $source = Join-Path $env:LOCALAPPDATA "GlassPill\$folder"
        if (Test-Path -LiteralPath $source -PathType Container) {
            New-Item -ItemType Directory -Path $report -Force | Out-Null
            Copy-Item -LiteralPath $source -Destination $report -Recurse -Force
            Write-Output "[testlab] Copied $report\$folder"
        } else {
            Write-Output "[testlab] No $folder directory"
        }
    } catch {
        $failures += "$folder - $_"
    }
}
if ($failures.Count) { throw ($failures -join [Environment]::NewLine) }
Write-Output '[testlab] ForceSafeMode=1, loader unregistered. Check the desktop before continuing.'
