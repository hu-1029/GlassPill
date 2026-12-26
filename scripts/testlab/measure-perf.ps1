#requires -Version 5.1
# 仅在已有快照的 Win11 交互测试桌面运行。默认使用现有实例，-StartHost 才做同进程加载对照。
[CmdletBinding()]
param(
    [ValidateRange(1,3600)][int]$IdleSeconds = 60,
    [ValidateRange(1,10000)][int]$Cycles = 200,
    [ValidateRange(1,1000)][int]$StepMs = 40,
    [string]$StartHost,
    [string]$OutputPath = (Join-Path (Get-Location) 'performance.md')
)
$ErrorActionPreference = 'Stop'

function Initialize-PerfProbe {
    if ('GlassPillPerf' -as [type]) { return }
    Add-Type -ReferencedAssemblies System.Windows.Forms,System.Drawing -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows.Forms;

public static class GlassPillPerf {
    [DllImport("user32.dll")] static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out int pid);
    [DllImport("user32.dll")] static extern bool IsZoomed(IntPtr h);
    [DllImport("user32.dll", SetLastError=true)] static extern uint GetGuiResources(IntPtr process, uint flags);
    public static long GuiObjects(Process process, uint flags) {
        var count=GetGuiResources(process.Handle,flags);
        if (count==0 && Marshal.GetLastWin32Error()!=0) return -1;
        return count;
    }
    [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int height, uint flags);
    [DllImport("user32.dll")] static extern IntPtr SendMessageTimeout(IntPtr h, uint msg, IntPtr w, IntPtr l, uint flags, uint ms, out IntPtr result);
    delegate bool EnumProc(IntPtr h, IntPtr data);
    [DllImport("user32.dll")] static extern bool EnumThreadWindows(uint tid, EnumProc callback, IntPtr data);
    delegate void WinEvent(IntPtr hook, uint evt, IntPtr h, int obj, int child, uint tid, uint time);
    [DllImport("user32.dll")] static extern IntPtr SetWinEventHook(uint first, uint last, IntPtr mod, WinEvent callback, int pid, uint tid, uint flags);
    [DllImport("user32.dll")] static extern bool UnhookWinEvent(IntPtr hook);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool K32GetProcessMemoryInfo(IntPtr handle, out Memory info, int size);
    [DllImport("kernel32.dll", SetLastError=true)] static extern bool QueryProcessCycleTime(IntPtr handle, out ulong cycles);
    public static ulong CycleCount(Process p) {
        ulong cycles;
        if (!QueryProcessCycleTime(p.Handle, out cycles)) throw new Win32Exception();
        return cycles;
    }
    // 仅 64 位 PROCESS_MEMORY_COUNTERS_EX2
    [StructLayout(LayoutKind.Explicit, Size=96)]
    struct Memory { [FieldOffset(80)] public long PrivateWorkingSet; }
    public static long PrivateWS(Process p) {
        Memory info;
        if (!K32GetProcessMemoryInfo(p.Handle, out info, Marshal.SizeOf(typeof(Memory)))) throw new Win32Exception();
        return info.PrivateWorkingSet;
    }
    public static int ShellPid() {
        int pid;
        if (GetWindowThreadProcessId(FindWindow("Shell_TrayWnd", null), out pid)==0) throw new Exception("No taskbar");
        return pid;
    }
    public static void Pump(int ms) {
        var t = Stopwatch.StartNew();
        do { Application.DoEvents(); Thread.Sleep(1); } while (t.ElapsedMilliseconds < ms);
        Application.DoEvents();
    }
    public static void Cycle(IntPtr h, int ms) {
        ShowWindow(h, 3);
        Pump(ms);
        if (!IsZoomed(h)) throw new Exception("Maximize failed");
        ShowWindow(h, 9);
        Pump(ms);
        if (IsZoomed(h)) throw new Exception("Restore failed");
    }
    // dwmapi.h 的 DWM_TIMING_INFO 采用单字节对齐。计数是桌面全局值。
    [StructLayout(LayoutKind.Sequential, Pack=1)]
    struct Timing {
        public uint size;
        public long rate, period, composeRate, blank, refresh;
        public uint dxRefresh;
        public long compose, frame;
        public uint dxPresent;
        public long refreshFrame, submitted;
        public uint dxSubmitted;
        public long confirmed;
        public uint dxConfirmed;
        public long refreshConfirmed;
        public uint dxRefreshConfirmed;
        public long late;
        public uint outstanding;
        public long displayedFrame, displayTime, displayedRefresh, completeFrame, completeTime, pendingFrame, pendingTime;
        public long displayed, complete, pending, available, dropped, missed;
        public long nextDisplayed, nextPresented, refreshesDisplayed, refreshesPresented, refreshStarted;
        public long pixelsReceived, pixelsDrawn, buffersEmpty;
    }
    [DllImport("dwmapi.dll")] static extern int DwmGetCompositionTimingInfo(IntPtr h, ref Timing timing);
    static bool ReadTiming(out Timing data) {
        data = new Timing();
        data.size = (uint)Marshal.SizeOf(typeof(Timing));
        return DwmGetCompositionTimingInfo(IntPtr.Zero, ref data)==0;
    }
    static double Probe(IntPtr h) {
        if (h==IntPtr.Zero) return -1;
        IntPtr reply;
        var t=Stopwatch.StartNew();
        if (SendMessageTimeout(h,0,IntPtr.Zero,IntPtr.Zero,2,100,out reply)==IntPtr.Zero) return Double.PositiveInfinity;
        return t.Elapsed.TotalMilliseconds;
    }
    public static string Drag(Form form, uint engineTid) {
        IntPtr tray=FindWindow("Shell_TrayWnd",null), engine=IntPtr.Zero, h=form.Handle;
        if (engineTid!=0) EnumThreadWindows(engineTid, delegate(IntPtr window, IntPtr data) {
            int pid;
            if (GetWindowThreadProcessId(window,out pid)==engineTid && pid==ShellPid()) engine=window;
            return engine==IntPtr.Zero;
        }, IntPtr.Zero);
        int moves=0, events=0;
        double shellMax=-1, engineMax=-1;
        WinEvent callback=delegate(IntPtr sender,uint evt,IntPtr target,int obj,int child,uint tid,uint time) {
            if (target==h && obj==0 && child==0) events++;
        };
        var hook=SetWinEventHook(0x800B,0x800B,IntPtr.Zero,callback,Process.GetCurrentProcess().Id,0,0);
        if (hook==IntPtr.Zero) throw new Exception("WinEvent observation failed");
        Timing a,b;
        bool timing=ReadTiming(out a);
        try {
            var t=Stopwatch.StartNew();
            while (t.ElapsedMilliseconds<10000) {
                int x=30+Math.Abs(moves*11%600-300);
                if (!SetWindowPos(h,IntPtr.Zero,x,60,0,0,0x15)) throw new Exception("Move failed");
                moves++;
                shellMax=Math.Max(shellMax,Probe(tray));
                engineMax=Math.Max(engineMax,Probe(engine));
                Pump(2);
            }
            timing &= ReadTiming(out b);
        } finally { UnhookWinEvent(hook); GC.KeepAlive(callback); }
        return String.Format("moves={0}, LOCATIONCHANGE={1}, trayMaxMs={2:F3}, engineMaxMs={3:F3}, {4}",
            moves,events,shellMax,engineMax,timing ? String.Format("DWM frames={0}, displayed={1}, dropped={2}, missed={3}, late={4}",
            b.frame-a.frame,b.displayed-a.displayed,b.dropped-a.dropped,b.missed-a.missed,b.late-a.late)
            + (b.displayed <= a.displayed ? " (no display progress)" : "") : "DWM unavailable");
    }
}
'@
}

function Get-PerfSample($Process, $Phase) {
    $Process.Refresh()
    if ($Process.HasExited -or [GlassPillPerf]::ShellPid() -ne $shell.Id) { throw '进程已更换，拒绝跨 PID 比较。' }
    [pscustomobject]@{
        Phase=$Phase; Name=$Process.ProcessName; Id=$Process.Id
        WorkingSet64=$Process.WorkingSet64; PrivateMemorySize64=$Process.PrivateMemorySize64
        PrivateWS=[GlassPillPerf]::PrivateWS($Process); Handles=$Process.HandleCount
        Gdi=[GlassPillPerf]::GuiObjects($Process,0); User=[GlassPillPerf]::GuiObjects($Process,1)
        CpuCycles=[GlassPillPerf]::CycleCount($Process)
        Cpu=$Process.TotalProcessorTime.TotalMilliseconds; Time=$clock.Elapsed.TotalMilliseconds
    }
}

function Get-SwitchCounts($Process) {
    $result = @{}
    foreach ($t in Get-CimInstance Win32_PerfRawData_PerfProc_Thread -Filter "IDProcess=$($Process.Id)") {
        $result[[int]$t.IDThread] = [long]$t.ContextSwitchesPersec
    }
    return $result
}

function Get-SwitchDelta($Before,$After) {
    if (!$Before.Count -or $Before.Count -ne $After.Count) { return 'N/A' }
    $sum=0L
    foreach ($key in $Before.Keys) {
        if (!$After.ContainsKey($key) -or $After[$key] -lt $Before[$key]) { return 'N/A' }
        $sum += $After[$key] - $Before[$key]
    }
    return $sum
}

function Get-LatencySummary($Lines,$ExplorerId,$Begin,$End,$Expected) {
    $times = @(foreach ($line in $Lines) {
        if ($line -match "\[perf\] pid=$ExplorerId zoomQpc=(\d+) changeQpc=(\d+)") {
            $first=[long]$Matches[1]
            $last=[long]$Matches[2]
            if ($first -ge $Begin -and $last -le $End -and $last -ge $first) {
                ($last-$first)*1000.0/[Diagnostics.Stopwatch]::Frequency
            }
        }
    })
    if (!$times.Count) { return "QPC 样本 0/$Expected，无法判定。" }
    $sorted=@($times | Sort-Object)
    $over=@($times | Where-Object { $_ -ge 2 }).Count
    'QPC 样本 {0}/{1}，P50 {2:F4} ms，P95 {3:F4} ms，最大 {4:F4} ms，≥ 2 ms 共 {5} 次。' -f $times.Count,$Expected,$sorted[[math]::Ceiling($times.Count*0.5)-1],$sorted[[math]::Ceiling($times.Count*0.95)-1],$sorted[-1],$over
}

function Test-Loaded {
    $shell.Refresh()
    return @($shell.Modules | Where-Object ModuleName -eq 'GlassLoader.dll').Count -eq 1
}

function Assert-Running {
    if (!(Test-Loaded)) { throw '未找到 GlassLoader.dll。' }
    $map = [IO.MemoryMappedFiles.MemoryMappedFile]::OpenExisting('Local\GlassPill.SharedState.v1',[IO.MemoryMappedFiles.MemoryMappedFileRights]::Read)
    try {
        $view = $map.CreateViewAccessor(0,0,[IO.MemoryMappedFiles.MemoryMappedFileAccess]::Read)
        try {
            # SharedStateV1，按契约双读序列号，排除安全模式、未运行的功能及其他 Shell 实例。
            if ($view.ReadUInt32(0) -ne 0x54535047 -or $view.ReadUInt32(4) -ne 1) { throw '共享协议不匹配。' }
            for ($attempt=0; $attempt -lt 100; $attempt++) {
                $seq=$view.ReadInt64(128)
                if ($seq % 2) { continue }
                $running=($view.ReadInt32(88) -eq $shell.Id -and $view.ReadInt32(108) -eq 2)
                $enabled=$false
                $id=[byte[]]::new(48)
                $count=$view.ReadUInt32(188)
                for ($i=0; $i -lt [Math]::Min(16,[int]$count); $i++) {
                    $offset=192+56*$i
                    [void]$view.ReadArray($offset,$id,0,48)
                    if ([Text.Encoding]::ASCII.GetString($id).TrimEnd([char]0) -eq 'taskbar_transparency' -and $view.ReadInt32($offset+48) -eq 3) { $enabled=$true }
                }
                [Threading.Thread]::MemoryBarrier()
                if ($view.ReadInt64(128) -eq $seq -and $running -and $enabled) { return }
            }
            throw '引擎或透明任务栏未运行，样本无效。'
        } finally { $view.Dispose() }
    } finally { $map.Dispose() }
}

function Add-Phase($Name) {
    foreach ($p in $app,$shell) { $rows.Add((Get-PerfSample $p $Name)) }
}

function Write-PerfTable {
    '# GlassPill 性能采样'
    ''
    "Win11 $build.$ubr $env:PROCESSOR_ARCHITECTURE · $(Get-Date -Format s) · idle=$IdleSeconds s · cycles=$Cycles · step=$StepMs ms"
    ''
    '|阶段|进程|PID|经过 ms|WorkingSet64 B|PrivateMemorySize64 B|Private WS B|HandleCount|GDI|USER|TotalProcessorTime ms|CPU cycles|'
    '|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|'
    foreach ($r in $rows) {
        '|{0}|{1}|{2}|{3:F1}|{4}|{5}|{6}|{7}|{8}|{9}|{10:F4}|{11}|' -f $r.Phase,$r.Name,$r.Id,$r.Time,$r.WorkingSet64,$r.PrivateMemorySize64,$r.PrivateWS,$r.Handles,$r.Gdi,$r.User,$r.Cpu,$r.CpuCycles
    }
    ''
    if ($StartHost) {
        $delta=$loaded.PrivateMemorySize64-$baseline.PrivateMemorySize64
        '- Explorer 未加载 CPU {0:F4} ms / {1:F1} ms，加载后私有字节增量 {2} B。' -f ($baseline.Cpu-$control.Cpu),($baseline.Time-$control.Time),$delta
        "- 未加载时连续移动 10 s，$controlDrag。此时无引擎线程。"
    }
    foreach ($p in $app,$shell) {
        $samples=@($rows | Where-Object { $_.Id -eq $p.Id -and $_.Phase -like 'idle*' })
        $cpu=$samples[-1].Cpu-$samples[0].Cpu
        $ms=$samples[-1].Time-$samples[0].Time
        '- {0} 空闲 CPU {1:F4} ms / {2:F1} ms（单核 {3:F6}%），私有工作集峰值 {4} B。' -f $p.ProcessName,$cpu,$ms,($cpu*100/$ms),($samples.PrivateWS | Measure-Object -Maximum).Maximum
        if ($p.Id -eq $app.Id) {
            $active=@(for ($i=1; $i -lt $samples.Count; $i++) {
                if ($samples[$i].CpuCycles -gt $samples[$i-1].CpuCycles) {
                    "$($samples[$i-1].Phase) → $($samples[$i].Phase)"
                }
            })
            "- 宿主 CPU 周期数增加的区间共 $($active.Count) 段。区间数不能换算为唤醒次数。"
            if ($active.Count) { "  - $($active -join '，')" }
        }
    }
    "- 宿主上下文切换增量 $switches，线程数 $($before.Count) → $($after.Count)（不区分唤醒原因）。"
    "- $latency"
    "- 连续移动 10 s，$drag。线程响应 -1 表示未找到目标，DWM 计数为全桌面。"
    if ($drag -match 'no display progress|DWM unavailable' -or
        ($StartHost -and $controlDrag -match 'no display progress|DWM unavailable')) {
        '- DWM 缺少有效的显示帧增量，无法判断是否掉帧。'
    }
}

if ($MyInvocation.InvocationName -eq '.') { return }
$build=[Environment]::OSVersion.Version.Build
if ($build -lt 22621 -or ![Environment]::Is64BitProcess -or ![Environment]::UserInteractive) { throw '需要 Win11 22621+ 的 64 位交互会话。' }
$ubr=(Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion').UBR
Initialize-PerfProbe
$shell=Get-Process -Id ([GlassPillPerf]::ShellPid())
$rows=[Collections.Generic.List[object]]::new()
$clock=[Diagnostics.Stopwatch]::StartNew()
$existing=@(Get-Process GlassPill -ErrorAction SilentlyContinue | Where-Object SessionId -eq $shell.SessionId)
if ($StartHost) {
    if ($existing.Count -or (Test-Loaded) -or (Get-Item -LiteralPath $StartHost).Name -ne 'GlassPill.exe') { throw '加载对照需要尚未运行宿主及加载器的干净会话。' }
    # 先在同一任务栏进程重放移动序列，再关闭窗口并等待对照静置，避免把移动开销计入空闲 CPU。
    $controlForm=[Windows.Forms.Form]::new()
    try {
        $controlForm.Text='GlassPill B11-S6'
        $controlForm.Show()
        [GlassPillPerf]::Pump(500)
        $rows.Add((Get-PerfSample $shell 'control-drag-start'))
        $controlDrag=[GlassPillPerf]::Drag($controlForm,0)
        $rows.Add((Get-PerfSample $shell 'control-drag-end'))
    } finally { $controlForm.Dispose() }
    Start-Sleep -Seconds 10
    if (Test-Loaded) { throw '未加载移动对照无效。' }
    $control=Get-PerfSample $shell 'control-start'
    $rows.Add($control)
    Start-Sleep -Seconds $IdleSeconds
    if (Test-Loaded) { throw '对照期间已有加载器。' }
    $baseline=Get-PerfSample $shell 'pre-load'
    $rows.Add($baseline)
    $app=Start-Process -FilePath $StartHost -WorkingDirectory (Split-Path (Resolve-Path -LiteralPath $StartHost)) -PassThru -WindowStyle Hidden
    Start-Sleep -Seconds 60
} else {
    if ($existing.Count -ne 1) { throw '当前会话需要唯一一个已稳定运行 60 秒的 GlassPill 实例。' }
    $app=$existing[0]
}
Assert-Running
$loaded=Get-PerfSample $shell 'loaded'
$rows.Add($loaded)
$before=Get-SwitchCounts $app
Add-Phase 'idle-0'
for ($s=0; $s -lt $IdleSeconds;) {
    $step=[math]::Min(10,$IdleSeconds-$s)
    Start-Sleep -Seconds $step
    $s+=$step
    Add-Phase "idle-$s"
}
$after=Get-SwitchCounts $app
$switches=Get-SwitchDelta $before $after
Assert-Running
$log=Join-Path $env:LOCALAPPDATA 'GlassPill\logs\engine.log'
$form=[Windows.Forms.Form]::new()
$trace=$null
try {
    $form.Text='GlassPill B11-S6'
    $form.Show()
    [GlassPillPerf]::Pump(500)
    for ($i=0; $i -lt 10; $i++) { [GlassPillPerf]::Cycle($form.Handle,$StepMs) }
    [GlassPillPerf]::Pump(3000)
    $trace=[Threading.EventWaitHandle]::new($false,'ManualReset','Local\GlassPill.PerfTrace.Event.v1')
    Add-Phase 'stress-start'
    $begin=[Diagnostics.Stopwatch]::GetTimestamp()
    for ($i=1; $i -le $Cycles; $i++) {
        [GlassPillPerf]::Cycle($form.Handle,$StepMs)
        if ($i % 100 -eq 0) { Add-Phase "cycle-$i" }
    }
    $end=[Diagnostics.Stopwatch]::GetTimestamp()
    Add-Phase 'stress-end'
    [GlassPillPerf]::Pump(10000)
    Add-Phase 'settled-10s'
    [GlassPillPerf]::Pump(20000)
    Add-Phase 'settled-30s'
    if ($Cycles -ge 500) {
        [GlassPillPerf]::Pump(30000)
        Add-Phase 'settled-60s'
    }
    $lines=Get-Content -LiteralPath $log -Encoding UTF8
    $latency=Get-LatencySummary $lines $shell.Id $begin $end $Cycles
    $engineTid=0
    foreach ($line in $lines) {
        if ($line -match "\[tid (\d+)\] \[(perf|boot)\] pid=$($shell.Id) (zoomQpc=|.*event=Initialize )") { $engineTid=[uint32]$Matches[1] }
    }
    Add-Phase 'drag-start'
    $drag=[GlassPillPerf]::Drag($form,$engineTid)
    Add-Phase 'drag-end'
} finally {
    if ($trace) { $trace.Dispose() }
    $form.Dispose()
}
Start-Sleep -Seconds 5
Assert-Running
Add-Phase 'closed'
$report=Write-PerfTable
$report | Set-Content -LiteralPath $OutputPath -Encoding UTF8
$report
