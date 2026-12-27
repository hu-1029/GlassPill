#Requires -Version 5.1
$ErrorActionPreference = 'Stop'
$sign = "$PSScriptRoot\..\release\sign.ps1"
$original = $env:GP_SIGN_MODE

function Assert-Rejected([string]$Mode, [string]$Expected) {
    $env:GP_SIGN_MODE = $Mode
    try {
        & $sign -Path $fixture
    } catch {
        if ($_.Exception.Message -notlike $Expected) { throw }
        return
    }
    throw "Unexpected signing success for $Mode"
}

try {
    $fixture = Join-Path ([IO.Path]::GetTempPath()) ("gp-" + [guid]::NewGuid() + ".exe")
    New-Item -ItemType File -Path $fixture | Out-Null
    foreach ($script in Get-ChildItem "$PSScriptRoot\..\release\*.ps1") {
        if ([BitConverter]::ToString([IO.File]::ReadAllBytes($script.FullName), 0, 3) -ne 'EF-BB-BF') {
            throw "Missing UTF-8 BOM: $script"
        }
    }
    $env:GP_SIGN_MODE = $null
    & $sign
    if ($LASTEXITCODE -ne 0) { throw 'Unsigned mode failed' }

    Assert-Rejected 'typo' 'Unsupported GP_SIGN_MODE*'
    # 隔离调用者的凭据，确保测试不会访问真实签名服务。
    foreach ($name in 'AZURE_TENANT_ID', 'GP_SIGN_THUMBPRINT', 'GP_PFX_PATH') {
        $previous = [Environment]::GetEnvironmentVariable($name)
        try {
            [Environment]::SetEnvironmentVariable($name, $null)
            switch ($name) {
                'AZURE_TENANT_ID' {
                    Assert-Rejected 'azure-trusted-signing' "*$name"
                    Assert-Rejected 'cloud-kms' "*$name"
                }
                'GP_SIGN_THUMBPRINT' { Assert-Rejected 'local-token' "*$name" }
                'GP_PFX_PATH' { Assert-Rejected 'pfx' "*$name" }
            }
        } finally {
            [Environment]::SetEnvironmentVariable($name, $previous)
        }
    }
} finally {
    $env:GP_SIGN_MODE = $original
    Remove-Item -LiteralPath $fixture -Force
}
Write-Host '[release] signing configuration tests passed'
