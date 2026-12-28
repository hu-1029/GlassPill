#Requires -Version 5.1
param(
    [switch]$Strict
)

$ErrorActionPreference = 'Stop'
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$roadmapDir = Join-Path $repoRoot 'docs\roadmap'
$templatePath = Join-Path $PSScriptRoot 'template.html'
$outputPath = Join-Path $roadmapDir 'index.html'

if (-not (Test-Path $templatePath)) {
    throw "Template not found: $templatePath"
}

function Read-Utf8([string]$path) {
    if (-not (Test-Path $path)) { return '' }
    return [System.IO.File]::ReadAllText($path, [System.Text.Encoding]::UTF8)
}

$boardFiles = Get-ChildItem -Path $roadmapDir -Filter 'B*.md' | Sort-Object Name
$boards = New-Object System.Collections.Generic.List[object]

$totalSteps = 0
$doneSteps = 0
$errors = New-Object System.Collections.Generic.List[string]

# Regex patterns built using Unicode codepoints so this script stays 100% pure ASCII-safe in PowerShell 5.1
$reHeader = '^#\s+(B\d{2})\s+(.+)$'
# **板块目标**： -> \u677f\u5757\u76ee\u6807
$reGoal   = '^>\s*\*\*\u677f\u5757\u76ee\u6807\*\*[\uff1a:]\s*(.+)$'
# Yellow check means CI passed, with acceptance deferred. Count only [x] as complete.
$reStep   = '^-\s+(\[[ xX]\]|\ud83d\udfe1\u2713)\s+\*\*(B\d{2}-S\d+)\*\*\s+(.+)$'
# > 规模：M ｜ 建议模型：... ｜ 前置：... ｜ 产出：...
# 规模=\u89c4\u6a21, 建议模型=\u5efa\u8bae\u6a21\u578b, 前置=\u524d\u7f6e, 产出=\u4ea7\u51fa, ｜=\uff5c, ：=\uff1a
$reMetaModel = '^>\s*\u89c4\u6a21[\uff1a:]\s*([^\uff5c|]+)[\uff5c|]\s*\u5efa\u8bae\u6a21\u578b[\uff1a:]\s*([^\uff5c|]+)[\uff5c|]\s*\u524d\u7f6e[\uff1a:]\s*([^\uff5c|]+)[\uff5c|]\s*\u4ea7\u51fa[\uff1a:]\s*(.+)$'
$reMeta      = '^>\s*\u89c4\u6a21[\uff1a:]\s*([^\uff5c|]+)[\uff5c|]\s*\u524d\u7f6e[\uff1a:]\s*([^\uff5c|]+)[\uff5c|]\s*\u4ea7\u51fa[\uff1a:]\s*(.+)$'

foreach ($file in $boardFiles) {
    $raw = Read-Utf8 $file.FullName
    $lines = $raw -replace "`r`n", "`n" -split "`n"

    $boardId = ''
    $boardTitle = ''
    $boardGoal = ''
    $steps = New-Object System.Collections.Generic.List[object]

    $curStep = $null
    $inFence = $false
    $fenceLines = New-Object System.Collections.Generic.List[string]
    $descLines = New-Object System.Collections.Generic.List[string]

    for ($i = 0; $i -lt $lines.Count; $i++) {
        $line = $lines[$i]

        if (-not $inFence -and $boardId -eq '' -and $line -match $reHeader) {
            $boardId = $Matches[1].Trim()
            $boardTitle = $Matches[2].Trim()
            continue
        }

        if (-not $inFence -and $curStep -eq $null -and $boardGoal -eq '' -and $line -match $reGoal) {
            $boardGoal = ($Matches[1].Trim() -replace '\*\*', '' -replace '`', '')
            continue
        }

        if (-not $inFence -and $line -match $reStep) {
            if ($curStep -ne $null) {
                $curStep.desc = (($descLines | Where-Object { $_ -ne '' }) -join ' ').Trim()
                if ([string]::IsNullOrWhiteSpace($curStep.prompt)) {
                    $errors.Add("Missing prompt block for $($curStep.id) in $($file.Name)")
                }
                if ([string]::IsNullOrWhiteSpace($curStep.modelShort)) {
                    $errors.Add("Missing model recommendation for $($curStep.id) in $($file.Name)")
                }
                $steps.Add([pscustomobject]$curStep)
            }
            $isDone = $Matches[1] -eq '[x]'
            $curStep = [ordered]@{
                id          = $Matches[2].Trim()
                title       = ($Matches[3].Trim() -replace '`', '')
                done        = $isDone
                scale       = 'M'
                modelTier   = ''
                modelShort  = ''
                modelReason = ''
                prereq      = ''
                output      = ''
                desc        = ''
                prompt      = ''
            }
            if (!$isDone -and $Matches[1] -ne '[ ]') { $curStep.deferred = $true }
            $totalSteps++
            if ($isDone) { $doneSteps++ }
            $descLines.Clear()
            continue
        }

        if ($curStep -ne $null) {
            if ($line.TrimStart().StartsWith('```')) {
                if (-not $inFence) {
                    $inFence = $true
                    $fenceLines.Clear()
                } else {
                    $inFence = $false
                    if ([string]::IsNullOrWhiteSpace($curStep.prompt)) {
                        $curStep.prompt = ($fenceLines -join "`n").Trim()
                    }
                }
                continue
            }

            if ($inFence) {
                $fenceLines.Add($line)
                continue
            }

            if ($line -match $reMetaModel) {
                $curStep.scale  = $Matches[1].Trim()
                $rawModel       = ($Matches[2].Trim() -replace '`', '')
                $curStep.prereq = ($Matches[3].Trim() -replace '`', '')
                $curStep.output = ($Matches[4].Trim() -replace '`', '')

                # Split "4 Neon（主力施工档：...）"
                if ($rawModel -match '^([^\uff08]+)\uff08(.+)\uff09$') {
                    $curStep.modelShort  = $Matches[1].Trim()
                    $curStep.modelReason = $Matches[2].Trim()
                } else {
                    $curStep.modelShort  = $rawModel
                    $curStep.modelReason = ''
                }

                if ($curStep.modelShort -match 'Astra|GPT\s*6') {
                    $curStep.modelTier = 'opus'
                } elseif ($curStep.modelShort -match 'Carbon') {
                    $curStep.modelTier = 'carbon'
                } else {
                    $curStep.modelTier = 'neon'
                }
                continue
            }

            if ($line -match $reMeta) {
                $curStep.scale  = $Matches[1].Trim()
                $curStep.prereq = ($Matches[2].Trim() -replace '`', '')
                $curStep.output = ($Matches[3].Trim() -replace '`', '')
                continue
            }

            $trimmed = $line.Trim()
            if ($trimmed -ne '' -and $trimmed -ne '---' -and -not $trimmed.StartsWith('>')) {
                if ([string]::IsNullOrWhiteSpace($curStep.prompt)) {
                    $descLines.Add(($trimmed -replace '\*\*', '' -replace '`', ''))
                }
            }
        }
    }

    if ($curStep -ne $null) {
        $curStep.desc = (($descLines | Where-Object { $_ -ne '' }) -join ' ').Trim()
        if ([string]::IsNullOrWhiteSpace($curStep.prompt)) {
            $errors.Add("Missing prompt block for $($curStep.id) in $($file.Name)")
        }
        if ([string]::IsNullOrWhiteSpace($curStep.modelShort)) {
            $errors.Add("Missing model recommendation for $($curStep.id) in $($file.Name)")
        }
        $steps.Add([pscustomobject]$curStep)
    }

    if ($boardId -eq '') {
        $errors.Add("Missing board header in $($file.Name)")
    }

    $boards.Add([pscustomobject][ordered]@{
        id    = $boardId
        file  = $file.Name
        title = $boardTitle
        goal  = $boardGoal
        steps = $steps.ToArray()
    })
}

if ($errors.Count -gt 0) {
    foreach ($e in $errors) { Write-Warning $e }
    if ($Strict) { throw "Roadmap validation failed with $($errors.Count) error(s)." }
}

$convFileName  = '00-' + (-join ([char[]]@(0x6267, 0x884c, 0x7ea6, 0x5b9a))) + '.md'
$issueFileName = (-join ([char[]]@(0x95ee, 0x9898, 0x8bb0, 0x5f55))) + '.md'

$payload = [ordered]@{
    generatedAt = (Get-Date).ToString('yyyy-MM-dd HH:mm')
    totalSteps  = $totalSteps
    doneSteps   = $doneSteps
    readme      = Read-Utf8 (Join-Path $roadmapDir 'README.md')
    conventions = Read-Utf8 (Join-Path $roadmapDir $convFileName)
    issues      = Read-Utf8 (Join-Path $roadmapDir $issueFileName)
    boards      = $boards.ToArray()
}

$json = ConvertTo-Json -InputObject $payload -Depth 10 -Compress
$safeJson = $json.Replace('</', '<\/')

# Embed the logo so the standalone desktop copy works outside the repository.
$icon = [Convert]::ToBase64String($utf8NoBom.GetBytes((Read-Utf8 (Join-Path $repoRoot 'logo\glasspill.svg'))))
$templateHtml = (Read-Utf8 $templatePath).Replace('__GLASSPILL_ICON__', $icon)
$finalHtml = $templateHtml.Replace('__ROADMAP_JSON_PAYLOAD__', $safeJson)

[System.IO.File]::WriteAllText($outputPath, $finalHtml, $utf8NoBom)
Write-Output ("Rendered {0} boards, {1}/{2} steps done -> {3}" -f $boards.Count, $doneSteps, $totalSteps, $outputPath)

# Auto-sync standalone copy to Desktop when running locally (skip in CI)
if (-not $env:GITHUB_ACTIONS) {
    $parentDir = Split-Path -Parent $repoRoot
    if (Test-Path $parentDir) {
        # GlassPill-构建规划表.html
        $desktopCopyName = 'GlassPill-' + (-join ([char[]]@(0x6784, 0x5efa, 0x89c4, 0x5212, 0x8868))) + '.html'
        $desktopCopyPath = Join-Path $parentDir $desktopCopyName
        [System.IO.File]::WriteAllText($desktopCopyPath, $finalHtml, $utf8NoBom)
        Write-Output ("Synced desktop copy -> {0}" -f $desktopCopyPath)
    }
}
