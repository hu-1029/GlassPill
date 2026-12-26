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

function Invoke-Package([string]$Package, [string]$Step, [string]$Mode='i', [int]$Expected=0) {
    $log = "$work\$Step.log"
    $result = Start-Process msiexec.exe -ArgumentList "/$Mode `"$Package`" /qn /norestart /L*v `"$log`"" -Wait -PassThru
    if ($result.ExitCode -ne $Expected) {
        Select-String -LiteralPath $log -Pattern 'Return value 3|Error [0-9]{4}|GlassLoader.dll|PrepareUpgrade|StageLoader|RetireLoader' -Context 1,0
        throw "$Step failed with exit code $($result.ExitCode), expected $Expected"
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
