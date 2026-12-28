#Requires -Version 5.1
[CmdletBinding()]
param(
    [ValidateSet('x64', 'arm64')][string[]]$Architecture = @('x64', 'arm64'),
    [string]$SourceArchive
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$info = Get-Content "$root\resources\version\version.json" -Raw -Encoding UTF8 | ConvertFrom-Json
$build = if ($env:GITHUB_RUN_NUMBER -match '^[0-9]+$') { $env:GITHUB_RUN_NUMBER } else { '0' }
$version = "$($info.major).$($info.minor).$($info.patch).$build"
$suffix = if (!$env:GP_SIGN_MODE -or $env:GP_SIGN_MODE -eq 'none') { '-unsigned' } else { '' }
$output = "$root\build\release\$version$suffix"
# 新建目录，拒绝将前一次发布的附件混进本次校验和。
New-Item -ItemType Directory -Path $output | Out-Null

$application = 'GlassPill.exe', 'GlassLoader.dll', 'GlassPillSettings.exe'
# 自定义操作和嵌入式 UI 的 DLL 也会在目标机上执行，必须在构建 MSI 前签名。
$payload = $application + 'GlassPillInstallerActions.dll'
foreach ($arch in $Architecture) {
    $dir = "$root\build\$arch-release"
    $bin = "$dir\bin"
    $prefix = "GlassPill-$version-$arch"
    $images = foreach ($name in $payload) {
        $image = Get-Item -LiteralPath "$bin\$name"
        if ($image.VersionInfo.FileVersion -ne $version -or $image.VersionInfo.ProductVersion -ne $version) {
            throw "$name does not match version $version"
        }
        $pdb = Get-Item -LiteralPath "$bin\$($image.BaseName).pdb"
        if (!$pdb.Length) { throw "Empty PDB: $pdb" }
        $image.FullName
    }

    # 此处顺序不可交换。WiX 嵌入已验签的文件，语言转换及 ICE 校验结束才可签 MSI。
    & "$PSScriptRoot\sign.ps1" -Path $images
    & "$root\installer\wix\build.ps1" -Architecture $arch
    $msi = "$dir\msi\$prefix.msi"
    $installer = New-Object -ComObject WindowsInstaller.Installer
    $db = $installer.OpenDatabase($msi, 0)
    $view = $db.OpenView("SELECT ``Value`` FROM ``Property`` WHERE ``Property`` = 'ProductVersion'")
    $view.Execute()
    if ($view.Fetch().StringData(1) -ne $version) { throw "MSI version mismatch: $prefix" }
    $view.Close()
    [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($view)
    [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($db)
    & "$PSScriptRoot\sign.ps1" -Path $msi

    Copy-Item -LiteralPath $msi -Destination "$output\$prefix$suffix.msi"
    Compress-Archive -Path "$bin\*.pdb" -DestinationPath "$output\$prefix-symbols$suffix.zip"
}

if ($SourceArchive) {
    Copy-Item -LiteralPath $SourceArchive -Destination "$output\GlassPill-$version-source.zip"
}
$checksums = foreach ($file in Get-ChildItem -LiteralPath $output -File | Sort-Object Name) {
    $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    "$hash  $($file.Name)"
}
[IO.File]::WriteAllText("$output\SHA256SUMS.txt", ($checksums -join "`n") + "`n")
Write-Host "[release] verified package inputs and wrote $output"
