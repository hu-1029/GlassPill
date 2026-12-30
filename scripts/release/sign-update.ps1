#Requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Assets,
    [Parameter(Mandatory)][ValidateRange(1,65535)][int]$Build,
    [Parameter(Mandatory)][string]$NotesZh,
    [Parameter(Mandatory)][string]$NotesEn
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../..").Path
$dir = (Resolve-Path -LiteralPath $Assets).Path
$info = Get-Content -Raw -LiteralPath "$root/resources/version/version.json" | ConvertFrom-Json
if ($info.label) { throw 'Stable releases only' }
$tag = "v$($info.major).$($info.minor).$($info.patch)"
$version = "$($tag.Substring(1)).$Build"
$commit = git -C $root rev-parse HEAD
if ($LASTEXITCODE -or $commit -notmatch '^[0-9a-f]{40}$') { throw 'Cannot read candidate commit' }
if ($NotesZh.Length -gt 512 -or $NotesEn.Length -gt 512) { throw 'Use short, plain-text notes' }
$expected = @()
$packages = [ordered]@{}
foreach ($arch in 'x64','arm64','source') {
    $ext = if ($arch -eq 'source') { 'zip' } else { 'msi' }
    $name = "GlassPill-$version-$arch.$ext"
    $file = Get-Item -LiteralPath (Join-Path $dir $name)
    $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
    $expected += "$hash  $name"
    if ($arch -eq 'source') {
        $zip = [IO.Compression.ZipFile]::OpenRead($file.FullName)
        try {
            $reader = [IO.StreamReader]::new($zip.GetEntry('BUILD.json').Open())
            try { $metadata = $reader.ReadToEnd() | ConvertFrom-Json } finally { $reader.Dispose() }
            if ($metadata.commit -cne $commit -or $metadata.build -ne $Build) { throw 'Source mismatch' }
        } finally { $zip.Dispose() }
        continue
    }
    if ($file.Length -le 0 -or $file.Length -gt 1GB) { throw 'Invalid package size' }
    $packages[$arch] = [ordered]@{
        url = "https://github.com/hu-1029/GlassPill/releases/download/$tag/$name"
        sizeBytes = $file.Length
        sha256 = $hash
        mandatory = $false
    }
}
if (Compare-Object $expected (Get-Content -LiteralPath "$dir/SHA256SUMS.txt") -CaseSensitive) {
    throw 'SHA256SUMS.txt mismatch'
}
$manifest = [ordered]@{
    schemaVersion = 1
    channel = 'stable'
    latestVersion = $version
    minOsBuild = 22621
    releaseDate = [DateTime]::UtcNow.ToString('yyyy-MM-dd')
    releaseNotesZh = $NotesZh
    releaseNotesEn = $NotesEn
    packages = $packages
}
# 只在已完成两份 MSI 和源码审查的维护机运行。脚本不写入 GitHub，不导出私钥。
$payload = [Text.Encoding]::UTF8.GetBytes(($manifest | ConvertTo-Json -Depth 5 -Compress))
$key = [Security.Cryptography.CngKey]::Open('GlassPill.Release.Update.P256.v1')
try {
    $public = [Convert]::ToHexString($key.Export([Security.Cryptography.CngKeyBlobFormat]::EccPublicBlob))
    $source = Get-Content -Raw -LiteralPath "$root/src/services/updater/src/release.cpp"
    if (!($source -replace '"\s+"','').Contains($public)) { throw 'Update public key mismatch' }
    $signer = [Security.Cryptography.ECDsaCng]::new($key)
    try {
        $alg = [Security.Cryptography.HashAlgorithmName]::SHA256
        $signature = $signer.SignData($payload, $alg)
        if ($signature.Length -ne 64 -or !$signer.VerifyData($payload,$signature,$alg)) { throw 'Invalid signature' }
        "<!--GlassPill-Update-v1:$([Convert]::ToHexString($payload)):$([Convert]::ToHexString($signature))-->"
    } finally { $signer.Dispose() }
} finally { $key.Dispose() }
