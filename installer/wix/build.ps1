#Requires -Version 5.1
param(
    [Parameter(Mandatory)][ValidateSet('x64', 'arm64')][string]$Architecture
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$bin = Join-Path $root "build\$Architecture-release\bin"
$out = Join-Path $root "build\$Architecture-release\msi"
New-Item -ItemType Directory -Path $out -Force | Out-Null

# 与 cmake/GpVersion.cmake 使用同一版本来源，本地构建号默认为 0。
$info = Get-Content "$root\resources\version\version.json" -Raw -Encoding UTF8 | ConvertFrom-Json
$release = "$($info.major).$($info.minor).$($info.patch)"
$build = if ($env:GITHUB_RUN_NUMBER -match '^[0-9]+$') { $env:GITHUB_RUN_NUMBER } else { '0' }
$version = "$release.$build"
$msi = Join-Path $out "GlassPill-$version-$Architecture.msi"

foreach ($file in 'GlassPill.exe', 'GlassLoader.dll', 'GlassPillSettings.exe') {
    $actual = (Get-Item -LiteralPath "$bin\$file").VersionInfo.FileVersion
    if ($actual -ne $version) { throw "$file version mismatch: expected $version, got $actual" }
}

$arguments = @(
    'build', '-arch', $Architecture, '-culture', 'en-US', '-loc', "$PSScriptRoot\en-US.wxl",
    # 注册和查找旧版使用相同的 CLSID_GlassLoaderShellService。
    '-d', 'LoaderClsid={3CE5E967-7A49-4DC4-91A2-28B76087B971}',
    '-d', "BinDir=$bin", '-d', "ProjectDir=$root", '-d', "Release=$release", '-d', "Build=$build", '-d', "Version=$version",
    "$PSScriptRoot\Package.wxs", "$PSScriptRoot\Components.wxs", "$PSScriptRoot\CustomActions.wxs",
    '-o', $msi
)
& wix @arguments
if ($LASTEXITCODE -ne 0) { throw "WiX build failed ($LASTEXITCODE)" }

& "$PSScriptRoot\localize.ps1" -Msi $msi

# ICE 只读验证安装数据库，x64 构建机也能验证 ARM64 包，无需安装或启动宿主。
& wix msi validate $msi
if ($LASTEXITCODE -ne 0) { throw "MSI validation failed ($LASTEXITCODE)" }
Write-Output "Validated $msi"
