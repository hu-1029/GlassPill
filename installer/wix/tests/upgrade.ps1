#Requires -Version 7.0
param([Parameter(Mandatory)][string]$Msi)

$ErrorActionPreference = 'Stop'
if ($env:RUNNER_ENVIRONMENT -ne 'github-hosted') { throw 'Disposable runner required' }
$installed = Join-Path $env:ProgramFiles 'GlassPill'
if (Test-Path $installed) { throw 'Expected clean runner' }
$root = (Resolve-Path "$PSScriptRoot\..\..\..").Path
$wixRoot = "$root\installer\wix"
$bin = "$root\build\x64-release\bin"
$work = (New-Item -ItemType Directory -Path "$env:RUNNER_TEMP\upgrade-$([guid]::NewGuid())").FullName
$old = "$work\previous.msi"
$Msi = (Resolve-Path $Msi).Path

# Generate a related, older MSI with the same component identities and two inert test windows.
Push-Location $work
try {
    rc.exe /nologo /fo old.res "$PSScriptRoot\old.rc"
    if ($LASTEXITCODE) { throw 'Failed to compile fixture version' }
    cl.exe /nologo /std:c++20 /W4 /WX /EHsc /utf-8 /MT "/I$root\src\base\core\include" "/I$root\src\contracts\ids\include" "$PSScriptRoot\old_app.cpp" /Fe:GlassPill.exe /link old.res user32.lib /SUBSYSTEM:WINDOWS
    if ($LASTEXITCODE) { throw 'Failed to compile fixture windows' }
    Copy-Item GlassPill.exe GlassPillSettings.exe
    link.exe /nologo /DLL /NOENTRY /MACHINE:X64 /OUT:GlassLoader.dll old.res
    if ($LASTEXITCODE) { throw 'Failed to link fixture DLL' }
    Copy-Item "$bin\GlassPillInstallerActions.dll" .
    wix build -arch x64 -culture en-US -loc "$wixRoot\en-US.wxl" -d 'LoaderClsid={3CE5E967-7A49-4DC4-91A2-28B76087B971}' -d "BinDir=$work" -d Release=0.0.0 -d Build=1 -d Version=0.0.0.1 "$wixRoot\Package.wxs" "$wixRoot\Components.wxs" "$wixRoot\CustomActions.wxs" -o $old
    if ($LASTEXITCODE) { throw 'Failed to build previous MSI' }
} finally {
    Pop-Location
}

# On the disposable runner, accept only our maintenance dialog. Never click a FilesInUse prompt.
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class TestMaintenance {
    private delegate bool Visitor(IntPtr window, IntPtr data);
    [DllImport("user32")] static extern bool EnumWindows(Visitor visitor, IntPtr data);
    [DllImport("user32")] static extern IntPtr GetDlgItem(IntPtr window, int id);
    [DllImport("user32", CharSet=CharSet.Unicode)]
    static extern int GetWindowText(IntPtr window, StringBuilder title, int size);
    [DllImport("user32", CharSet=CharSet.Unicode)]
    static extern IntPtr SendMessageTimeout(IntPtr window, uint msg, int size, StringBuilder text,
                                            uint flags, uint timeout, out IntPtr result);
    [DllImport("user32")] static extern bool PostMessage(IntPtr window, uint msg, IntPtr wp, IntPtr lp);
    public static bool ContinueUpgrade() {
        bool found = false;
        EnumWindows((window, data) => {
            var text = new StringBuilder(256);
            GetWindowText(window, text, 256);
            if (text.ToString() != "GlassPill") return true;
            var option = GetDlgItem(window, 103);
            var ok = GetDlgItem(window, 1);
            if (option == IntPtr.Zero || ok == IntPtr.Zero) return true;
            SendMessageTimeout(option, 13, 256, text, 2, 500, out _);
            if (text.ToString() != "Restart Windows Explorer after the upgrade") return true;
            found = PostMessage(window, 0x0111, new IntPtr(1), ok);
            return !found;
        }, IntPtr.Zero);
        return found;
    }

    [DllImport("msi")] static extern uint MsiCreateRecord(uint fields);
    [DllImport("msi", CharSet=CharSet.Unicode)] static extern uint MsiRecordSetString(uint record, uint field, string value);
    [DllImport("msi")] static extern uint MsiCloseHandle(uint handle);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)] delegate int Handler(uint message, uint record);
    public static void CheckHandler(string dll, int expected) {
        var library = NativeLibrary.Load(dll);
        uint record = MsiCreateRecord(2);
        try {
            var handle = Marshal.GetDelegateForFunctionPointer<Handler>(NativeLibrary.GetExport(library, "EmbeddedUIHandler"));
            if (handle(0x05000000, record) != 0) throw new Exception("Unexpected handling before preparation");
            foreach (var action in new[]{"PrepareUpgrade", "PrepareUninstall"}) {
                MsiRecordSetString(record, 1, action);
                handle(0x08000000, record);
                MsiRecordSetString(record, 1, "GlassLoader.dll");
                int actual = handle(0x05000000, record);
                if (actual != expected) throw new Exception($"{action}: expected {expected}, got {actual}");
                if (action == "PrepareUpgrade") {
                    foreach (var step in new[]{"InstallInitialize", "RemoveExistingProducts", "InstallValidate"}) {
                        MsiRecordSetString(record, 1, step);
                        handle(0x08000000, record);
                    }
                    MsiRecordSetString(record, 1, "GlassLoader.dll");
                    if (handle(0x05000000, record) != expected) throw new Exception("Nested uninstall lost protection");
                }
                MsiRecordSetString(record, 1, "PlanLoaderUpgrade");
                handle(0x08000000, record);
                if (handle(0x05000000, record) != 0) throw new Exception("Unexpected handling after validation");
            }
        } finally {
            MsiCloseHandle(record);
            NativeLibrary.Free(library);
        }
    }
}
'@

function Invoke-Package([string]$Package, [string]$Step, [string]$Mode='i', [int]$Expected=0) {
    $log = "$work\$Step.log"
    $ui = switch ($Step) {
        'upgrade'  { '/qf' }
        'rollback' { '/qn ADDLOCAL=Main REMOVE=DesktopShortcut' }
        default    { '/qn' }
    }
    $result = Start-Process msiexec.exe -ArgumentList "/$Mode `"$Package`" $ui /norestart /L*v! `"$log`"" -PassThru
    $confirmed = $false
    $limit = [DateTime]::UtcNow.AddSeconds(60)
    while (!$result.WaitForExit(200)) {
        if ($Step -eq 'upgrade' -and !$confirmed) { $confirmed = [TestMaintenance]::ContinueUpgrade() }
        if ([DateTime]::UtcNow -gt $limit) {
            Select-String -LiteralPath $log -Pattern 'EmbeddedUI|Doing action:|FilesInUse|RESTART MANAGER|Error [0-9]{4}|Skipping action: Prepare|EEUI|1607|Return value 3' |
                Select-Object -Last 52 | ForEach-Object { $_.Line }
            throw "$Step blocked by unexpected UI (maintenance confirmed: $confirmed)"
        }
    }
    if ($result.ExitCode -ne $Expected) {
        Select-String -LiteralPath $log -Pattern 'Return value 3|Error [0-9]{4}|GlassLoader.dll|PrepareUpgrade|StageLoader|RetireLoader' -Context 1,0
        throw "$Step failed with exit code $($result.ExitCode), expected $Expected"
    }
    if ($Step -eq 'upgrade') {
        if (!$confirmed) { throw 'Full UI did not show the maintenance dialog' }
        foreach ($entry in 'UILevel = 5','REMOVE = DesktopShortcut','Doing action: PrepareUpgrade',
                           'Doing action: StageLoader','Doing action: StartUpgradedHost') {
            if (!(Select-String -LiteralPath $log -SimpleMatch $entry -Quiet)) { throw "Missing $entry" }
        }
        Write-Output 'Verified full UI with REMOVE=DesktopShortcut, without dismissing any file-in-use dialog'
    }
    Write-Output "$Step exit code $($result.ExitCode)"
}

function Get-ProductCode([string]$Package) {
    $db = $installer.OpenDatabase($Package, 0)
    $view = $db.OpenView("SELECT ``Value`` FROM ``Property`` WHERE ``Property`` = 'ProductCode'")
    [void]$view.Execute()
    $code = $view.Fetch().StringData(1)
    [void]$view.Close()
    [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($view)
    [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($db)
    return [string]$code
}

function Get-ProductState([string]$Code) {
    # ProductState is an indexed COM property. PowerShell 7 may bind it as a method and throw.
    return $installer.GetType().InvokeMember('ProductState', [Reflection.BindingFlags]::GetProperty, $null, $installer, @($Code))
}

$installer = New-Object -ComObject WindowsInstaller.Installer
$oldCode = Get-ProductCode $old
$newCode = Get-ProductCode $Msi
if ($oldCode -eq $newCode) { throw 'Expected a major upgrade' }
# In a private copy, fail after the install script has executed and before the commit.
$broken = "$work\rollback.msi"
Copy-Item -LiteralPath $Msi -Destination $broken
$db = $installer.OpenDatabase($broken, 1)
foreach ($sql in @(
    "INSERT INTO ``CustomAction`` (``Action``,``Type``,``Target``) VALUES ('TestRollback',19,'Expected test failure')",
    "INSERT INTO ``InstallExecuteSequence`` (``Action``,``Sequence``) VALUES ('InstallExecute',6500)",
    "INSERT INTO ``InstallExecuteSequence`` (``Action``,``Sequence``) VALUES ('TestRollback',6550)"
)) {
    $view = $db.OpenView($sql)
    [void]$view.Execute()
    [void]$view.Close()
    [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($view)
}
$db.Commit()
[void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($db)
Invoke-Package $old 'install-previous'
$apps = @()
$module = [IntPtr]::Zero
try {
    # Hold an inert image mapping independently of the host throughout rollback and upgrade.
    $module = [Runtime.InteropServices.NativeLibrary]::Load("$installed\GlassLoader.dll")
    [TestMaintenance]::CheckHandler("$bin\GlassPillInstallerActions.dll", 5) # IDIGNORE for the mapped DLL alone.
    Invoke-Package $broken 'rollback' 'i' 1603
    if (!(Select-String -Quiet -LiteralPath "$work\rollback.log" -Pattern 'Expected test failure') -or
        (Get-ProductState $oldCode) -ne 5 -or (Get-ProductState $newCode) -eq 5 -or
        (Get-ChildItem $installed -Filter 'GlassLoader.old.*.dll') -or
        (Get-ChildItem $installed -Filter 'GlassLoader.pending.*.dll')) {
        Get-Content "$work\rollback.log" | Select-String 'TestRollback|StageLoader|RestoreLoader|Return value 3|error [0-9]{4}'
        throw 'Did not roll back at the expected point'
    }
    foreach ($file in 'GlassPill.exe','GlassPillSettings.exe','GlassLoader.dll') {
        if ((Get-FileHash "$installed\$file").Hash -ne (Get-FileHash "$work\$file").Hash) {
            throw "Rollback file mismatch: $file"
        }
    }
    $apps += Start-Process "$installed\GlassPill.exe" -ArgumentList '/host' -WindowStyle Hidden -PassThru
    $apps += Start-Process "$installed\GlassPillSettings.exe" -ArgumentList '/settings' -WindowStyle Hidden -PassThru
    foreach ($app in $apps) {
        if (!$app.WaitForInputIdle(10000) -or $app.HasExited) { throw 'Expected live old application' }
    }
    [TestMaintenance]::CheckHandler("$bin\GlassPillInstallerActions.dll", 0) # Keep the native prompt for busy EXEs.
    $cache = Join-Path $env:LOCALAPPDATA 'GlassPill\cache'
    New-Item -ItemType Directory -Path $cache -Force | Out-Null
    Set-Content -LiteralPath "$cache\upgrade-marker" -Value 'keep'
    Invoke-Package $Msi 'upgrade'
    if (!(Test-Path "$cache\upgrade-marker")) { throw 'Upgrade executed standalone uninstall cleanup' }
    foreach ($app in $apps) {
        if (!$app.HasExited -or $app.ExitCode -ne 0) { throw 'The old application did not exit normally' }
    }
    if ((Get-ProductState $oldCode) -ne -1 -or (Get-ProductState $newCode) -ne 5) {
        throw 'Expected only the new product to remain registered'
    }
    foreach ($file in 'GlassPill.exe','GlassPillSettings.exe','GlassLoader.dll') {
        if ((Get-FileHash "$installed\$file").Hash -ne (Get-FileHash "$bin\$file").Hash) {
            throw "Upgrade file mismatch: $file"
        }
    }
    $backups = @(Get-ChildItem $installed -Filter 'GlassLoader.old.*.dll')
    if ($backups.Count -gt 1) { throw 'Unexpected backup count' }
    if ($backups.Count) {
        $pending = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager').PendingFileRenameOperations
        if (!($pending | Where-Object { $_.EndsWith($backups[0].FullName) })) { throw 'Backup cleanup was not scheduled' }
    }
    Write-Output 'Verified automatic upgrade under a live DLL mapping without reboot (exit 0)'
} finally {
    if ($module -ne [IntPtr]::Zero) { [Runtime.InteropServices.NativeLibrary]::Free($module) }
}
# 用无入口点的测试映像占住真实安装路径，独立卸载期间保持映射。
Copy-Item -LiteralPath "$work\GlassLoader.dll" -Destination "$installed\GlassLoader.dll" -Force
$module = [Runtime.InteropServices.NativeLibrary]::Load("$installed\GlassLoader.dll")
try {
    Invoke-Package $Msi 'remove-upgrade' 'x'
    if ((Get-ProductState $newCode) -ne -1 -or (Test-Path $cache)) {
        throw 'Product or cache survived standalone uninstall'
    }
    foreach ($file in 'GlassPill.exe','GlassPillSettings.exe','GlassLoader.dll') {
        if (Test-Path "$installed\$file") { throw "Uninstall left $file" }
    }
    if (Test-Path $installed) {
        $pending = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager').PendingFileRenameOperations
        foreach ($entry in Get-ChildItem -LiteralPath $installed -Force) {
            if ($entry.Name -notmatch '^GlassLoader\.old\.\d+\.dll$' -or
                !($pending | Where-Object { $_.EndsWith($entry.FullName) })) {
                throw "Unexpected uninstall residue: $entry"
            }
        }
    }
    Write-Output 'Verified standalone uninstall with a mapped DLL and no restart request'
} finally {
    [Runtime.InteropServices.NativeLibrary]::Free($module)
}
