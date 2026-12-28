#Requires -Version 7.0
param([Parameter(Mandatory)][string]$BinDir)

$ErrorActionPreference = 'Stop'

function Assert-Rejected([scriptblock]$Action, [string]$Reason) {
    try {
        & $Action
    } catch {
        if ($_.Exception.Message -notlike "*$Reason*") { throw }
        return
    }
    throw "未拒绝异常样本：$Reason"
}

$tempDir = New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid()))
try {
    # 仅使用临时副本。先让真实文件通过审查，再逐项制造失败条件。
    Copy-Item "$BinDir\Glass*.exe","$BinDir\Glass*.dll" -Destination $tempDir.FullName
    . "$PSScriptRoot\..\release\av-hygiene-check.ps1" -BinDir $tempDir.FullName

    foreach ($api in 'CreateRemoteThread','CreateRemoteThreadEx','WriteProcessMemory','VirtualAllocEx',
        'NtCreateThreadEx','QueueUserAPC','SetWindowsHookEx','SetWindowsHookExA','SetWindowsHookExW') {
        Assert-Rejected { Assert-Imports @('   02A GetLastError', "   21D $api") } $api
    }
    Assert-Rejected { Assert-Imports @('Summary') } '具名导入'
    foreach ($value in ' ', 'todo', 'PLACEHOLDER') {
        Assert-Rejected { Assert-Version @{VersionInfo = @{CompanyName = $value}} } 'CompanyName'
    }

    $sample = Get-Item -LiteralPath "$tempDir\GlassPill.exe"
    [IO.File]::AppendAllText($sample.FullName, '!')
    Assert-Rejected { Assert-Image $sample } 'PE 校验和错误'
    foreach ($encoding in [Text.Encoding]::UTF8, [Text.Encoding]::Unicode) {
        [IO.File]::WriteAllBytes($sample.FullName, $encoding.GetBytes('JoinPath(L"C:\\Users\\", L"folder")'))
        Assert-Paths $sample
        foreach ($path in 'X:\Users\Example\file.txt', 'Y:/project/source.cpp') {
            [IO.File]::WriteAllBytes($sample.FullName, $encoding.GetBytes($path))
            Assert-Rejected { Assert-Paths $sample } '开发者目录'
        }
    }
} finally {
    Remove-Item -LiteralPath $tempDir.FullName -Force -Recurse
}
Write-Host '[av] 反例检查全部通过'
