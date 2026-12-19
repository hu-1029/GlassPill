#requires -Version 5.1

# 按进程及本次 DLL 入口分组。日志可能异步、乱序，只有 QPC 能用于比较先后。
function ConvertFrom-BootTimeline {
    param(
        [string[]]$Lines, [int]$ExplorerPid, [long]$Since, [long]$Until,
        [string]$Mode, [long]$ExternalVisible = 0
    )
    $samples = @{}
    $run = 0L
    $hz = 0L
    $pattern = "\[boot\] pid=$ExplorerPid run=(\d+) event=(\w+) qpc=(\d+) hz=(\d+)$"
    foreach ($line in $Lines) {
        if ($line -notmatch $pattern) { continue }
        $id = [long]$Matches[1]
        $event = $Matches[2]
        $tick = [long]$Matches[3]
        $frequency = [long]$Matches[4]
        if ($id -lt $Since -or $id -gt $Until -or $id -lt $run -or $tick -lt $id -or
            $tick -gt $Until -or $frequency -le 0) { continue }
        if ($id -gt $run) {
            $samples = @{}
            $run = $id
            $hz = $frequency
        }
        if ($hz -eq $frequency -and !$samples.ContainsKey($event)) { $samples[$event] = $tick }
    }
    $actual = if ($samples.Injected) { 'Injected' } elseif ($samples.XamlHostHook) { 'XamlHostHook' }
              elseif ($samples.ShellServiceObject) { 'ShellServiceObject' } else { 'Unknown' }
    $attach = if ($samples.HookAttach) { 'HookAttach' } else { 'Attach' }
    $tray = if ($samples.TrayAlreadyVisible) { 'TrayAlreadyVisible' } else { 'TrayVisible' }
    $missing = @('DllMain','SsoOpen','Initialize',$attach,'BackgroundWrite',$tray |
        Where-Object { !$samples.ContainsKey($_) })
    $status = if ($missing.Count) { 'Incomplete' }
              elseif ($actual -ne $Mode) { 'WrongSource' }
              elseif ($Mode -eq 'XamlHostHook' -and !$samples.HookAttach) { 'Fallback' }
              elseif ($samples.TrayAlreadyVisible) { 'AlreadyVisible' }
              else { 'Observed' }
    $row = [ordered]@{
        ExplorerPid = $ExplorerPid
        Requested = $Mode
        Actual = $actual
        Status = $status
        Missing = $missing -join ','
        RunQpc = $run
        Hz = $hz
        AttachPath = $attach
        TrayObservation = $tray
    }
    foreach ($key in 'DllMain','SsoOpen','Initialize',$attach,'BackgroundWrite',$tray) {
        $column = if ($key -eq $tray) { 'Tray' } elseif ($key -eq $attach) { 'Attach' } else { $key }
        $row["${column}Us"] = if ($samples[$key]) { [math]::Round(($samples[$key] - $run) * 1e6 / $hz, 3) }
    }
    # 外部探针和引擎均只能提供可见时刻上界。负差值可证实写入晚于可见观测。
    $visible = $samples[$tray]
    if ($ExternalVisible -and $hz -eq [Diagnostics.Stopwatch]::Frequency) {
        $row['ExternalUs'] = [math]::Round(($ExternalVisible - $run) * 1e6 / $hz, 3)
        if (!$visible -or $ExternalVisible -lt $visible) { $visible = $ExternalVisible }
    } else { $row['ExternalUs'] = $null }
    $row['LeadUs'] = if ($visible -and $samples.BackgroundWrite) {
        [math]::Round(($visible - $samples.BackgroundWrite) * 1e6 / $hz, 3)
    }
    [pscustomobject]$row
}
