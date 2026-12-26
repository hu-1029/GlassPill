#Requires -Version 5.1
param([Parameter(Mandatory)][string]$Msi)

$ErrorActionPreference = 'Stop'
$installer = New-Object -ComObject WindowsInstaller.Installer

function Read-Strings([string]$Path) {
    [xml]$xml = Get-Content -LiteralPath $Path -Raw -Encoding UTF8
    $strings = @{}
    foreach ($entry in $xml.WixLocalization.String) {
        $strings.Add($entry.Id, $entry.Value)
    }
    return $strings
}

# 在未提交的数据库副本中只改本地化字段，保留产品标识、文件、短文件名和安装逻辑。
function Set-Translation($Database, $Source, $Target) {
    $translations = @{}
    foreach ($key in $Source.Keys) {
        if (-not $Target[$key]) { throw "Missing translation: $key" }
        $translations.Add($Source[$key], $Target[$key])
    }
    foreach ($query in @(
        'SELECT `Property`, `Value` FROM `Property`',
        "SELECT ``Feature``, ``Title`` FROM ``Feature`` WHERE ``Feature``='DesktopShortcut'",
        'SELECT `Shortcut`, `Name` FROM `Shortcut`',
        'SELECT `Condition`, `Description` FROM `LaunchCondition`'
    )) {
        $view = $Database.OpenView($query)
        $view.Execute()
        while ($record = $view.Fetch()) {
            if ($query.EndsWith('FROM `Property`') -and $record.StringData(1) -notin @(
                'ProductLanguage','GpRemoveText','GpUpgradeText','GpPurgeLabel','GpRestartLabel',
                'GpCancelLabel','GpContinueLabel')) { continue }
            $value = $record.StringData(2)
            $start = $value.IndexOf('|') + 1
            $text = $value.Substring($start)
            if (-not $translations.ContainsKey($text)) { throw "Unmapped MSI string: $text" }
            $record.StringData(2) = $value.Substring(0, $start) + $translations[$text]
            $view.Modify(2, $record) # msiViewModifyUpdate
        }
        $view.Close()
        # 在下一种语言重用副本前释放视图持有的数据库句柄。
        [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($view)
    }
}

# Windows Installer 根据摘要中的语言列表选择以十进制 LANGID 命名的内嵌转换。
# 未匹配的系统使用列表首项（英语）。所有架构均保留 WiX 写入的原始平台标识。
$base = Read-Strings "$PSScriptRoot\en-US.wxl"
$languages = @($base.Language)
$scratch = [IO.Path]::GetTempFileName()
$transform = "$scratch.mst"
try {
    Copy-Item -LiteralPath $Msi -Destination $scratch -Force
    $database = $installer.OpenDatabase($Msi, 1)
    foreach ($file in Get-ChildItem -LiteralPath $PSScriptRoot -Filter '*.wxl' -File) {
        if ($file.Name -eq 'en-US.wxl') { continue }
        $target = Read-Strings $file.FullName
        $id = $target.Language
        if ($id -notmatch '^[1-9][0-9]*$' -or $id -in $languages) { throw "Invalid language: $id" }

        $localized = $installer.OpenDatabase($scratch, 1)
        try {
            Set-Translation $localized $base $target
            if (-not $localized.GenerateTransform($database, $transform)) { throw "Empty transform: $id" }
            $localized.CreateTransformSummaryInfo($database, $transform, 0, 0)
        } finally {
            [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($localized)
        }

        $view = $database.OpenView('INSERT INTO `_Storages` (`Name`, `Data`) VALUES (?, ?)')
        $record = $installer.CreateRecord(2)
        $record.StringData(1) = $id
        $record.SetStream(2, $transform)
        $view.Execute($record)
        $view.Close()
        [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($view)
        [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($record)
        $languages += $id
    }
    if ('2052' -notin $languages) { throw 'Missing Simplified Chinese transform' }
    $summary = $database.SummaryInformation(1)
    $platform = $summary.Property(7).Split(';')[0]
    $template = "$platform;$($languages -join ',')"
    $summary.Property(7) = $template
    $summary.Persist()
    [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($summary)
    $database.Commit()
} finally {
    if ($database) { [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($database) }
    Remove-Item -LiteralPath $scratch, $transform -Force -ErrorAction SilentlyContinue
}

# 从最终文件读回各语言。只在内存中应用转换，跨架构验证也无需执行安装。
foreach ($id in $languages) {
    $check = $installer.OpenDatabase($Msi, 0)
    try {
        if ($check.SummaryInformation(0).Property(7) -ne $template) { throw 'Invalid language list' }
        if ($id -ne $base.Language) { $check.ApplyTransform(":$id", 0) }
        $view = $check.OpenView("SELECT ``Value`` FROM ``Property`` WHERE ``Property``='ProductLanguage'")
        $view.Execute()
        if ($view.Fetch().StringData(1) -ne $id) { throw "Invalid MSI language: $id" }
        $view.Close()
        Write-Output "Verified MSI language $id ($platform)"
    } finally {
        [void][Runtime.InteropServices.Marshal]::FinalReleaseComObject($check)
    }
}
