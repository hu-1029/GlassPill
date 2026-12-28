#Requires -Version 5.1
[CmdletBinding()]
param([string[]]$Path)

$ErrorActionPreference = 'Stop'
$mode = if ($env:GP_SIGN_MODE) { $env:GP_SIGN_MODE } else { 'none' }
if ($mode -eq 'none') {
    Write-Host '[sign] unsigned: GP_SIGN_MODE=none, skipping Authenticode signing.'
    exit 0
}

function Assert-Settings([string[]]$Names) {
    foreach ($name in $Names) {
        if ([string]::IsNullOrWhiteSpace([Environment]::GetEnvironmentVariable($name))) {
            throw "Missing signing setting: $name"
        }
    }
}

if (!$Path) { throw 'Specify the files to sign with -Path.' }
$files = foreach ($item in $Path) {
    $file = Get-Item -LiteralPath $item
    if ($file.PSIsContainer -or $file.Extension -notin '.exe', '.dll', '.msi') {
        throw "Unsupported signing target: $item"
    }
    $file
}
if (($files.Extension -contains '.msi') -and ($files.Extension -match '^\.(exe|dll)$')) {
    throw 'Sign binaries and MSI in separate stages.'
}

$timestamp = 'http://timestamp.digicert.com'
$metadata = $null
try {
    if ($mode -in 'azure-trusted-signing', 'cloud-kms') {
        Assert-Settings AZURE_TENANT_ID, AZURE_CLIENT_ID, AZURE_CLIENT_SECRET
    }
    switch ($mode) {
        'azure-trusted-signing' {
            Assert-Settings GP_SIGN_DLIB, GP_SIGN_ENDPOINT, GP_SIGN_ACCOUNT, GP_SIGN_PROFILE
            $timestamp = 'http://timestamp.acs.microsoft.com'
            $metadata = [IO.Path]::GetTempFileName()
            $json = @{
                Endpoint = $env:GP_SIGN_ENDPOINT
                CodeSigningAccountName = $env:GP_SIGN_ACCOUNT
                CertificateProfileName = $env:GP_SIGN_PROFILE
            } | ConvertTo-Json
            [IO.File]::WriteAllText($metadata, $json)
            $options = @('/dlib', $env:GP_SIGN_DLIB, '/dmdf', $metadata)
        }
        'cloud-kms' {
            Assert-Settings GP_KEY_VAULT_URL, GP_KEY_VAULT_CERTIFICATE
            # -kvm 通过 DefaultAzureCredential 读取环境变量，密钥不出现在命令行。
            $options = @('-kvm', '-kvu', $env:GP_KEY_VAULT_URL, '-kvc', $env:GP_KEY_VAULT_CERTIFICATE)
        }
        'local-token' {
            Assert-Settings GP_SIGN_THUMBPRINT
            if ($env:GP_SIGN_THUMBPRINT -notmatch '^[a-fA-F0-9]{40}$') { throw 'Invalid certificate thumbprint.' }
            $options = @('/sha1', $env:GP_SIGN_THUMBPRINT)
        }
        'pfx' {
            Assert-Settings GP_PFX_PATH, GP_PFX_PASSWORD
            $options = @('/f', (Get-Item -LiteralPath $env:GP_PFX_PATH).FullName, '/p', $env:GP_PFX_PASSWORD)
        }
        default { throw 'Unsupported GP_SIGN_MODE.' }
    }

    # 统一使用 x64 工具和插件，签名目标本身可以是 ARM64。
    $tool = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.*\x64\signtool.exe" |
        Sort-Object { [version]$_.Directory.Parent.Name } -Descending | Select-Object -First 1
    if (!$tool) { $tool = Get-Item (Get-Command signtool.exe -CommandType Application).Source }
    foreach ($file in $files) {
        Write-Host "[sign] $mode $($file.Name)"
        if ($mode -eq 'cloud-kms') {
            & AzureSignTool.exe sign -fd SHA256 -tr $timestamp -td SHA256 @options $file.FullName
        } else {
            & $tool.FullName sign /fd SHA256 /tr $timestamp /td SHA256 @options $file.FullName
        }
        if ($LASTEXITCODE -ne 0) { throw "Signing failed for $($file.Name) ($LASTEXITCODE)" }

        # /tw 对缺少时间戳给出警告，SignTool 的警告退出码也必须中断发布。
        & $tool.FullName verify /pa /tw $file.FullName
        if ($LASTEXITCODE -ne 0) { throw "Verification failed for $($file.Name) ($LASTEXITCODE)" }
    }
} finally {
    if ($metadata) { Remove-Item -LiteralPath $metadata -Force }
}
