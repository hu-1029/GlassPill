#Requires -Version 7.0
# 在 MSVC 开发者环境运行。PEReader 和 SDK 工具只读磁盘文件，支持交叉检查 ARM64。
[CmdletBinding()]
param([Parameter(Mandatory)][string]$BinDir)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$version = Get-Content "$root\resources\version\version.json" -Raw -Encoding UTF8 | ConvertFrom-Json
$build = if ($env:GITHUB_RUN_NUMBER -match '^\d+$') { $env:GITHUB_RUN_NUMBER } else { '0' }
$expectedVersion = "$($version.major).$($version.minor).$($version.patch).$build"

# 用系统实现重新计算，避免只判断 CheckSum 字段非零。
if (-not ('GlassPill.ImageHlp' -as [type])) {
    Add-Type -Namespace GlassPill -Name ImageHlp -MemberDefinition @"
[System.Runtime.InteropServices.DllImport("imagehlp.dll", ExactSpelling = true,
    CharSet = System.Runtime.InteropServices.CharSet.Unicode)]
public static extern uint MapFileAndCheckSumW(string file, out uint stored, out uint computed);
"@
}

function Assert-Imports([string[]]$Lines) {
    # 同时扫描普通导入和延迟导入，覆盖 Win32 的 A/W、Ex 变体。
    $blocked = '\b(CreateRemoteThread(?:Ex)?|WriteProcessMemory|VirtualAllocEx(?:Numa)?|NtCreateThreadEx|QueueUserAPC2?|SetWindowsHookEx[AW]?)\b'
    foreach ($line in $Lines) {
        if ($line -match $blocked) { throw "禁止的导入 $($Matches[1])" }
    }
    if (-not ($Lines -match '^\s+[0-9A-F]+\s+[a-z_]\w*\s*$')) { throw 'dumpbin 未解析到具名导入' }
}

function Assert-Version($File) {
    $info = $File.VersionInfo
    foreach ($field in 'CompanyName','FileDescription','ProductName','OriginalFilename','LegalCopyright') {
        $value = $info.$field
        if ([string]::IsNullOrWhiteSpace($value) -or $value -match 'TODO|placeholder') {
            throw "VERSIONINFO 无效字段 $field"
        }
    }
    if ($info.OriginalFilename -ine $File.Name -or $info.ProductName -cne $version.product -or
        $info.FileVersion -ne $expectedVersion -or $info.ProductVersion -ne $expectedVersion) {
        throw "VERSIONINFO 与文件名或产品版本 $expectedVersion 不符"
    }
}

function Assert-Manifest($File) {
    $id = if ($File.Extension -eq '.dll') { 2 } else { 1 }
    $temp = [IO.Path]::GetTempFileName()
    try {
        & mt.exe -nologo "-inputresource:$($File.FullName);#$id" "-out:$temp"
        if ($LASTEXITCODE) { throw "无法提取清单 #$id" }
        $xml = [xml]::new()
        $xml.XmlResolver = $null
        $xml.Load($temp)
        $assembly = $xml.DocumentElement
        $level = $xml.SelectSingleNode("//*[local-name()='requestedExecutionLevel']")
        if ($assembly.LocalName -ne 'assembly' -or $assembly.NamespaceURI -ne 'urn:schemas-microsoft-com:asm.v1' -or
            $assembly.manifestVersion -ne '1.0' -or $level.level -ne 'asInvoker' -or $level.uiAccess -ne 'false') {
            throw '清单缺少有效的 assembly 或普通用户权限声明'
        }
        if ($File.Name -in 'GlassPill.exe','GlassPillSettings.exe' -and
            (!$assembly.assemblyIdentity.name -or !$assembly.compatibility -or
             !$xml.SelectSingleNode("//*[local-name()='dpiAwareness' and text()='PerMonitorV2']"))) {
            throw '应用清单缺少身份、兼容性或 DPI 声明'
        }
    } finally {
        Remove-Item -LiteralPath $temp -Force
    }
}

function Assert-Image($File) {
    $pe = [System.Reflection.PortableExecutable.PEReader]::new($File.OpenRead())
    try {
        $header = $pe.PEHeaders.PEHeader
        if (-not ($header.DllCharacteristics -band 0x4000) -or !$header.LoadConfigTableDirectory.Size) {
            throw '缺少 Guard CF 或加载配置'
        }
        if (-not ($header.DllCharacteristics -band 0x40) -or !$header.BaseRelocationTableDirectory.Size) {
            throw '缺少 DYNAMICBASE 或重定位表'
        }
        # 仅允许本项目 MSVC、Detours 和符号测试夹具的节布局。未知节（含 UPX）交人工审查。
        $known = '.text','.rdata','.data','.pdata','.reloc','.rsrc','.fptable','.detourc','.detourd'
        if ($File.Name -eq 'gp_symbol_target.dll') { $known += '.gptext' }
        $entry = $header.AddressOfEntryPoint
        $entryInCode = $false
        foreach ($section in $pe.PEHeaders.SectionHeaders) {
            $flags = $section.SectionCharacteristics
            if ($section.Name -cnotin $known -or
                (($flags -band 0x20000000) -and (($flags -band 0x80000000L) -or $section.Name -notin '.text','.gptext'))) {
                throw "非预期节或可写可执行节 $($section.Name)"
            }
            if ($section.Name -ceq '.text' -and ($flags -band 0x20000000) -and
                $entry -ge $section.VirtualAddress -and $entry -lt ($section.VirtualAddress + $section.SizeOfRawData)) {
                $entryInCode = $true
            }
        }
        if (!$entryInCode) { throw '入口点不在 .text 原始代码中' }

        $records = @($pe.ReadDebugDirectory() | Where-Object Type -eq CodeView)
        if ($records.Count -ne 1 -or $pe.ReadCodeViewDebugDirectoryData($records[0]).Path -ine "$($File.BaseName).pdb") {
            throw 'CodeView 应只含同名 PDB 文件名，请检查 /PDBALTPATH:%_PDB%'
        }
    } finally {
        $pe.Dispose()
    }
    [uint32]$stored = 0
    [uint32]$computed = 0
    $status = [GlassPill.ImageHlp]::MapFileAndCheckSumW($File.FullName, [ref]$stored, [ref]$computed)
    if ($status -ne 0 -or !$stored -or $stored -ne $computed) {
        throw "PE 校验和错误 /RELEASE (status=$status stored=$stored computed=$computed)"
    }
}

function Assert-Paths($File) {
    # 检查窄字符串和两种对齐下的 UTF-16LE，失败日志不打印个人路径。
    $bytes = [IO.File]::ReadAllBytes($File.FullName)
    # 静态调试 CRT、SDK 和预编译 GoogleTest 自带构建路径，不属于开发者目录。
    $tools = 'Program Files(?: \(x86\))?\\(?:Windows Kits|Microsoft Visual Studio)|1\\s\\src\\vctools|vcpkg\\buildtrees\\gtest'
    # 单独的 Users 根目录（如断言文本中的结束引号）不包含用户名。
    $profilePath = '(?:users|documents and settings)\\[^\\\x00-\x1f:<>"|?*]'
    $sourcePath = '[^\x00:<>"|?*\r\n]{1,240}\.(?:pdb|cpp|cxx|hpp|h)\b'
    $pattern = "(?i)[a-z]:\\(?!(?:$tools)\\)(?:$profilePath|$sourcePath)"
    foreach ($decoded in [Text.Encoding]::UTF8.GetString($bytes),
                         [Text.Encoding]::Unicode.GetString($bytes),
                         [Text.Encoding]::Unicode.GetString($bytes, 1, $bytes.Length - 1)) {
        $text = $decoded.Replace('://', '//').Replace('/', '\').Replace('\\', '\')
        foreach ($dir in $root, $env:USERPROFILE, $env:GITHUB_WORKSPACE) {
            if ($dir -and $text.Contains("$dir\", [StringComparison]::OrdinalIgnoreCase)) {
                throw '包含当前工作区或用户目录绝对路径'
            }
        }
        # 仅排除路径处理用例的固定输入，不按测试程序整体放行。
        switch ($File.Name) {
            'gp_test_apps_host.exe' { $text = $text -replace '[CD]:\\+Users\\+(李 明|aNN lEe|ANN\.LEE)\\+', '' }
            'gp_test_base_os.exe' { $text = $text -replace 'C:\\+Users\\+Admin\\+AppData', '' }
            'gp_test_base_pe.exe' { $text = $text.Replace('D:\build\synthetic\Sample.pdb','').Replace('C:\Symbols\Build\Taskbar.View.pdb','') }
            'gp_test_services_symbol_resolver.exe' {
                $text = $text.Replace('D:\agent\_work\out\Taskbar.View.pdb','').Replace('D:\Temp\Symbols\Taskbar.View.pdb','')
            }
        }
        if ($text -match $pattern) {
            throw '包含开发者目录或源文件绝对路径'
        }
    }
}

foreach ($name in 'GlassPill.exe','GlassLoader.dll','GlassPillSettings.exe','GlassPillInstallerActions.dll') {
    if (!(Test-Path -LiteralPath (Join-Path $BinDir $name) -PathType Leaf)) { throw "缺少 $name" }
}
$files = @(Get-ChildItem -LiteralPath $BinDir -File -Force -Recurse | Where-Object Extension -in '.exe','.dll')
$failed = 0
foreach ($file in $files) {
    try {
        $imports = & dumpbin.exe /nologo /imports $file.FullName
        if ($LASTEXITCODE) { throw "dumpbin /imports 失败 ($LASTEXITCODE)" }
        Assert-Imports $imports
        Assert-Version $file
        Assert-Image $file
        Assert-Manifest $file
        Assert-Paths $file
        Write-Host "[av] PASS $($file.Name) $expectedVersion imports VERSIONINFO checksum CFG ASLR sections manifest PDB paths"
    } catch {
        $failed++
        Write-Warning "[av] $($file.Name): $($_.Exception.Message)"
    }
}
if ($failed) { throw "二进制审查失败 $failed / $($files.Count)" }
Write-Host "[av] $($files.Count) 个文件全部通过"
