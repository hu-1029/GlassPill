#requires -Version 5.1
[CmdletBinding()]
param([Parameter(Mandatory=$true)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$version = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
if ([int]$version.CurrentBuildNumber -lt 22621) { throw '需要 Win11 Build 22621 或更新版本。' }
$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if ($principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { throw '请在普通用户 PowerShell 中采集。' }
# 只保存窗口身份与状态，不读取标题、文本、命令行或用户路径。
Add-Type -TypeDefinition @"
using System;
using System.Text;
using System.Collections.Generic;
using System.Diagnostics;
using System.Runtime.InteropServices;
public static class GlassPillWindowBaseline {
 public delegate bool Callback(IntPtr hwnd, IntPtr param);
 [DllImport("user32.dll")] static extern bool EnumThreadWindows(uint thread, Callback callback, IntPtr param);
 [DllImport("user32.dll")] static extern bool EnumWindows(Callback callback, IntPtr param);
 [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr parent, Callback callback, IntPtr param);
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr hwnd, StringBuilder text, int count);
 [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
 [DllImport("user32.dll")] static extern IntPtr GetParent(IntPtr hwnd);
 [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr hwnd);
 [DllImport("dwmapi.dll")] static extern int DwmGetWindowAttribute(IntPtr hwnd, uint attr, out uint value, uint size);
 [DllImport("user32.dll")] static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr extra);
 [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
 [DllImport("user32.dll")] static extern IntPtr GetTopWindow(IntPtr parent);
 [DllImport("user32.dll")] static extern IntPtr GetWindow(IntPtr hwnd, uint command);
 public class Window {
  public bool foreground;
  public long handle; public long parent; public string process; public string className;
  public bool visible; public uint? cloaked; public int cloakHresult;
 }
 static Window Read(IntPtr hwnd) {
  uint pid; GetWindowThreadProcessId(hwnd, out pid);
  string process;
  try { process = Process.GetProcessById((int)pid).ProcessName + ".exe"; } catch { return null; }
  var name = new StringBuilder(256); GetClassName(hwnd, name, name.Capacity);
  uint cloak; int hr = DwmGetWindowAttribute(hwnd,14,out cloak,4);
  return new Window {handle=hwnd.ToInt64(),parent=GetParent(hwnd).ToInt64(),process=process,className=name.ToString(),visible=IsWindowVisible(hwnd),cloaked=hr>=0?(uint?)cloak:null,cloakHresult=hr};
 }
 static HashSet<long> observed = new HashSet<long>();
 public static Window[] Snapshot() {
  var result = new List<Window>();
  EnumWindows((h,p)=> {
   var w=Read(h); if(w==null) return true;
   if(w.process=="explorer.exe" || w.process=="StartMenuExperienceHost.exe" || w.process=="SearchHost.exe" || w.process=="SearchApp.exe" || w.process=="ShellExperienceHost.exe") result.Add(w);
   if(w.className=="Shell_TrayWnd" || w.className=="Shell_SecondaryTrayWnd") {
    EnumChildWindows(h,(child,unused)=> {var c=Read(child); if(c!=null) result.Add(c); return true;},IntPtr.Zero);
   }
   return true;
  },IntPtr.Zero);
  // EnumWindows 在新版 Windows 上可能不包含沉浸式应用窗口，补枚举 Shell 线程。
  var seen = new HashSet<long>(); foreach(var w in result) seen.Add(w.handle);
  foreach(var process in Process.GetProcesses()) {
   if(process.SessionId!=Process.GetCurrentProcess().SessionId) continue;
   if(process.ProcessName!="explorer" && process.ProcessName!="StartMenuExperienceHost" && process.ProcessName!="SearchHost" && process.ProcessName!="SearchApp" && process.ProcessName!="ShellExperienceHost" && process.ProcessName!="ShellHost") continue;
   try { foreach(ProcessThread thread in process.Threads) EnumThreadWindows((uint)thread.Id,(h,p)=> {var w=Read(h); if(w!=null && seen.Add(w.handle)) result.Add(w); return true;},IntPtr.Zero); } catch(InvalidOperationException) { }
  }
  var visited = new HashSet<long>();
  for(var h=GetTopWindow(IntPtr.Zero);h!=IntPtr.Zero && visited.Count<10000 && visited.Add(h.ToInt64());h=GetWindow(h,2)) {
   var w=Read(h); if(w!=null && (w.process=="StartMenuExperienceHost.exe" || w.process=="SearchHost.exe") && !result.Exists(v=>v.handle==w.handle)) result.Add(w);
  }
  var foreground = GetForegroundWindow(); var active = Read(foreground);
  if(active!=null) {
   var existing=result.Find(w=>w.handle==active.handle);
   if(existing!=null) existing.foreground=true; else {active.foreground=true;result.Add(active);}
   EnumChildWindows(foreground,(h,p)=> {var w=Read(h); if(w!=null && !result.Exists(v=>v.handle==w.handle)) result.Add(w); return true;},IntPtr.Zero);
  }
  if(active!=null && (active.process=="explorer.exe" || active.process=="SearchHost.exe" || active.process=="StartMenuExperienceHost.exe")) observed.Add(active.handle);
  foreach(var handle in observed) {var w=Read(new IntPtr(handle)); if(w!=null && !result.Exists(v=>v.handle==handle)) result.Add(w);}
  return result.ToArray();
 }
 public static void OpenStart() {
  keybd_event(0x11,0,0,UIntPtr.Zero); Press(0x1B,false); keybd_event(0x11,0,2,UIntPtr.Zero);
 }
 public static void Press(byte key, bool win) {
  if(win) keybd_event(0x5B,0,0,UIntPtr.Zero);
  keybd_event(key,0,0,UIntPtr.Zero); System.Threading.Thread.Sleep(60); keybd_event(key,0,2,UIntPtr.Zero);
  if(win) keybd_event(0x5B,0,2,UIntPtr.Zero);
 }
}
"@
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$states = [ordered]@{}
$states['initial'] = @([GlassPillWindowBaseline]::Snapshot())
foreach ($scenario in @(@{name='start';key=0x5B;win=$false}, @{name='search';key=0x53;win=$true}, @{name='taskview';key=0x09;win=$true})) {
 try {
  if ($scenario.name -eq 'start') { [GlassPillWindowBaseline]::OpenStart() } else { [GlassPillWindowBaseline]::Press([byte]$scenario.key, $scenario.win) }
  Start-Sleep -Milliseconds 1800
  $states[$scenario.name + '-open'] = @([GlassPillWindowBaseline]::Snapshot())
 } finally {
  [GlassPillWindowBaseline]::Press(0x1B, $false)
 }
 Start-Sleep -Milliseconds 1200
 $states[$scenario.name + '-closed'] = @([GlassPillWindowBaseline]::Snapshot())
}
$version = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion'
[ordered]@{ schemaVersion=1; build=[int]$version.CurrentBuildNumber; ubr=$version.UBR; states=$states } |
 ConvertTo-Json -Depth 10 | Set-Content -LiteralPath (Join-Path $OutputDirectory 'windows.json') -Encoding UTF8