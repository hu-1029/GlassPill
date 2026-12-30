#Requires -Version 5.1
[CmdletBinding()]
param([Parameter(Mandatory)][long]$RunId)

$ErrorActionPreference = 'Stop'
$root = Join-Path $env:LOCALAPPDATA 'GlassPill-ReleaseArchive'
if (!(Test-Path -LiteralPath "$root\gnupg\private-keys-v1.d")) { throw 'Missing local archive key' }
$repo = 'hu-1029/GlassPill'
$run = gh run view $RunId -R $repo --json workflowName,conclusion,headSha,number | ConvertFrom-Json
if ($LASTEXITCODE -or $run.workflowName -ne 'Release' -or $run.conclusion -ne 'success') {
    throw 'Expected a successful Release run'
}

# 只接受该次发布的两个架构，按运行编号隔离，保留原始密文供备份。
$folder = "run-$RunId"
$destination = Join-Path $root $folder
New-Item -ItemType Directory -Path $destination | Out-Null
gh run download $RunId -R $repo --pattern 'GlassPill-v*-release-symbols' --dir $destination
if ($LASTEXITCODE) { throw 'Cannot download symbol archives' }
Add-Type -AssemblyName System.IO.Compression.FileSystem
Push-Location $root
try {
    foreach ($arch in 'x64','arm64') {
        $files = @(Get-ChildItem -LiteralPath $destination -Recurse -File -Filter "*-$arch-release-symbols.zip.gpg")
        if ($files.Count -ne 1 -or $files[0].Name -cnotmatch "^GlassPill-([0-9]+\.[0-9]+\.[0-9]+\.$($run.number)-$arch-release)-symbols\.zip\.gpg$") {
            throw "Unexpected $arch archive"
        }
        $label = $Matches[1]
        $file = $files[0]
        $digest = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        $expected = (Get-Content -LiteralPath "$($file.DirectoryName)\SHA256SUMS.txt" -Raw).Trim()
        if ("$digest  $($file.Name)" -cne $expected) { throw "Checksum mismatch: $arch" }
        $inputPath = "$folder/$($file.Directory.Name)/$($file.Name)"
        $outputPath = "$folder/$($file.BaseName)"
        gpg --homedir ./gnupg --batch --output "$outputPath.partial" --decrypt $inputPath
        if ($LASTEXITCODE) { throw "Cannot decrypt $arch archive" }
        $zip = [IO.Compression.ZipFile]::OpenRead("$root/$outputPath.partial")
        try {
            $reader = [IO.StreamReader]::new($zip.GetEntry('BUILD.json').Open())
            try { $info = $reader.ReadToEnd() | ConvertFrom-Json } finally { $reader.Dispose() }
            if ($info.commit -cne $run.headSha -or $info.run_id -ne "$RunId" -or $info.version_and_preset -cne $label) {
                throw "Build mismatch: $arch"
            }
        } finally { $zip.Dispose() }
        Move-Item -LiteralPath "$outputPath.partial" -Destination $outputPath
        Write-Output "$root/$outputPath"
    }
} finally { Pop-Location }
